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
 * @brief The C/C++ language binding of the DRMAA interface
 *
 * DRMAA - Distributed Resource Management Application API - is a DRM system
 * independent interface for submitting and controlling jobs, specified by the
 * Open Grid Forum; see www.drmaa.org. This file is Cluster Scheduler's
 * implementation of the C binding, the library an application links against
 * as `libdrmaa`.
 *
 * Almost every entry point here is the same shape: check the arguments the
 * specification demands, call the `japi_*` function of the same name in
 * `japi.cc`, and turn its result and its diagnosis text into a DRMAA
 * error code and the caller's `error_diagnosis` buffer. The session, the
 * event client thread and the job list all live in JAPI, so the behaviour is
 * documented there and the specification conformance here.
 *
 * The other half of the file is the translation of a DRMAA job template into
 * a Cluster Scheduler job - drmaa_job2sge_job() and the `drmaa_*2*_opt()`
 * helpers below it, which turn the job template attributes into the command
 * line options `qsub` would have been given.
 */
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <unistd.h>
#include <cctype>
#include <cerrno>
#include <optional>
#include <string>
#include <tuple>
#include <vector>
#include <pthread.h>

#include <pthread.h>
#include <pwd.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_time.h"

#include "drmaa.h"
#include "msg_drmaa.h"
#include "japi.h"
#include "japiP.h"

#include "sgeobj/sge_answer.h"

/* CLIENTS/COMMON */
#include "ocs_client_parse.h"

/* COMMON */
#include "msg_common.h"
#include "ocs_parse_job.h"
#include "parse_qsub.h"
#include "sge_options.h"
#include "symbols.h"

/* UTI */
#include "uti/ocs_string_format.h"
#include "uti/sge_parse_args.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_profiling.h"
#include "uti/sge_log.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_stdio.h"

/* RMON */
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_strerror.h"

/* SGEOBJ */
#include "sgeobj/sge_job.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/config.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "sgeobj/tom/ocs_tom_NSV.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_SPA.h"
#include "sgeobj/tom/ocs_tom_VA.h"

/** The environment of the process, read when a job template inherits it */
#if defined(DARWIN10)
#  include <crt_externs.h>
#  define environ (*_NSGetEnviron())
#else
extern char **environ;
#endif

namespace {

/**
 * @brief A text that goes into a buffer of the DRMAA caller when it goes out of scope
 *
 * The C binding hands a buffer and its length in for every text it returns: the error diagnosis, a
 * job id, an attribute value. The JAPI layer writes into text(), and the destructor copies the
 * text into the buffer, cut off silently where it does not fit, with a terminating NUL. The
 * buffer also gets its NUL at construction, so it is an empty string on every return path.
 * Without a buffer (nullptr) the text is collected and dropped.
 *
 * @p size has the meaning of the former sge_dstring_init(): the bytes of the buffer, the NUL
 * included, so the callers pass the DRMAA length + 1 where the C binding counts without the NUL.
 * A size of 0 leaves room for the NUL only (the former code then had no bound at all).
 */
class DrmaaBuffer {
   char *buffer_;
   size_t room_;
   std::string text_;

public:
   /**
    * @brief Bind the caller's buffer and terminate it
    *
    * @param buffer the caller's buffer, may be nullptr
    * @param size   bytes of @p buffer including the NUL
    */
   DrmaaBuffer(char *buffer, const size_t size) : buffer_(buffer), room_(size > 0 ? size - 1 : 0) {
      if (buffer_ != nullptr) {
         buffer_[0] = '\0';
      }
   }

   /**
    * @brief Copy the text into the caller's buffer, at most size - 1 characters and the NUL
    */
   ~DrmaaBuffer() {
      if (buffer_ != nullptr) {
         const size_t len = std::min(strlen(text_.c_str()), room_);
         memcpy(buffer_, text_.data(), len);
         buffer_[len] = '\0';
      }
   }

   DrmaaBuffer(const DrmaaBuffer &) = delete;
   DrmaaBuffer &operator=(const DrmaaBuffer &) = delete;

   /**
    * @brief The text that goes into the buffer
    *
    * @return the text, valid as long as this object
    */
   std::string &text() {
      return text_;
   }
};

} // namespace

/**
 * @brief Replace a diagnosis text by the texts of an answer list
 *
 * What the former answer_list_to_dstring() did.
 *
 * @param[in]  alp  the AN list
 * @param[out] diag the diagnosis text
 *
 * @note MT-NOTE: ocs_drmaa_answer_list_to_diag() is MT safe
 */
static void ocs_drmaa_answer_list_to_diag(const ocs::tom::ConstList<ocs::tom::AN> alp, std::string &diag) {
   diag.clear();
   ocs_answer_list_text_append(diag, alp);
}

static int drmaa_is_attribute_supported(const char *name, bool vector, std::string &diag);
static drmaa_attr_names_t *drmaa_fill_string_vector(const char *name[]);

static std::tuple<int, ocs::tom::ElementPtr<ocs::tom::JB>>
drmaa_job2sge_job(const drmaa_job_template_t *drmaa_jt, int is_bulk, int start, int end, int step, std::string &diag);
static int drmaa_path2path_opt(ocs::tom::ConstList<ocs::tom::VA> attrs, ocs::tom::ListPtr<ocs::tom::SPA> &args,
                               int is_bulk, const char *attribute_key,
                               const char *sw, int opt, std::string &diag,
                               bool bFileStaging);
static int drmaa_path2wd_opt(ocs::tom::ConstList<ocs::tom::VA> attrs, ocs::tom::ListPtr<ocs::tom::SPA> &args,
                             int is_bulk, std::string &diag);
static int drmaa_path2sge_path(ocs::tom::ConstList<ocs::tom::VA> attrs, int is_bulk,
                               const char *attribute_key, int do_wd,
                               std::optional<std::string> &new_path, std::string &diag);
static void prune_arg_list(ocs::tom::List<ocs::tom::SPA> args);
static void opt_list_append_default_drmaa_opts(ocs::tom::ListPtr<ocs::tom::SPA> &opts);
static ocs::tom::ListPtr<ocs::tom::SPA> merge_drmaa_options(ocs::tom::ListPtr<ocs::tom::SPA> &&opts_default,
                                                            ocs::tom::ListPtr<ocs::tom::SPA> &&opts_defaults,
                                                            ocs::tom::ListPtr<ocs::tom::SPA> &&opts_scriptfile,
                                                            ocs::tom::ListPtr<ocs::tom::SPA> &&opts_job_cat,
                                                            ocs::tom::ListPtr<ocs::tom::SPA> &&opts_native,
                                                            ocs::tom::ListPtr<ocs::tom::SPA> &&opts_drmaa);
static int opt_list_append_opts_from_drmaa_attr(ocs::tom::ListPtr<ocs::tom::SPA> &args,
                                                ocs::tom::ConstList<ocs::tom::VA> attrs,
                                                ocs::tom::ConstList<ocs::tom::NSV> vattrs, int is_bulk,
                                                std::string &diag);
static std::optional<std::string> drmaa_time2sge_time(const char *drmaa_time, std::string &diag);
static std::optional<std::string> drmaa_get_home_directory(const char *username,
                                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
static std::optional<std::string> drmaa_expand_wd_path(const char *username, const char *path,
                                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
static int drmaa_set_bulk_range(ocs::tom::ListPtr<ocs::tom::SPA> &opts, int start, int end, int step,
                                ocs::tom::ListPtr<ocs::tom::AN> *alp);
static drmaa_attr_names_t *drmaa_fill_supported_nonvector_attributes(std::string &diag);
static drmaa_attr_names_t *drmaa_fill_supported_vector_attributes(std::string &diag);
static int drmaa_parse_contact_string(const char *contact, std::optional<std::string> &session);

/** @brief Printf like callback used to report the usage of a job category */
typedef void (*print_func_t)(const char *fmt, ...);
static std::vector<std::string> sge_get_qtask_args(const char *taskname,
                                                  ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

/**
 * The non-vector job template attributes this implementation supports. Every
 * name passed to drmaa_set_attribute() is checked against this array, and
 * drmaa_get_attribute_names() returns it.
 */
static const char *drmaa_supported_nonvector[] = {
   DRMAA_REMOTE_COMMAND,        /* mandatory */
   DRMAA_JS_STATE,              /* mandatory */
   DRMAA_WD,                    /* mandatory */
   DRMAA_JOB_NAME,              /* mandatory */
   DRMAA_INPUT_PATH,            /* mandatory */
   DRMAA_OUTPUT_PATH,           /* mandatory */
   DRMAA_ERROR_PATH,            /* mandatory */
   DRMAA_JOIN_FILES,            /* mandatory */
   DRMAA_JOB_CATEGORY,          /* mandatory */
   DRMAA_NATIVE_SPECIFICATION,  /* mandatory */
   DRMAA_BLOCK_EMAIL,           /* mandatory */
   DRMAA_START_TIME,            /* mandatory */
   /* the optional attributes (deadline time, wallclock and duration limits) are not supported */
   nullptr
};

/**
 * The vector job template attributes this implementation supports. Checked by
 * drmaa_set_vector_attribute() and returned by
 * drmaa_get_vector_attribute_names().
 */
static const char *drmaa_supported_vector[] = {
   DRMAA_V_ARGV,  /* mandatory */
   DRMAA_V_ENV,   /* mandatory */
   DRMAA_V_EMAIL, /* mandatory */
   nullptr
};

/**
 * @brief ENABLE_CWD_ENV - enables the parsing of the -cwd switch in the sge_request,
 */
#define ENABLE_CWD_ENV "SGE_DRMAA_ALLOW_CWD"

/* module global variables */
static pthread_mutex_t qtask_mutex = PTHREAD_MUTEX_INITIALIZER;
static ocs::tom::ListData *task_config = nullptr;
static int mode_verbose = 0;

/**
 * @brief Read the qtask files into the task configuration
 *
 * Reads the cluster global qtask file and the user's ~/.qtask file, merges
 * the user entries into the cluster entries and replaces #task_config with
 * the result. Task names containing '/' are skipped. A cluster entry whose
 * name starts with '!' cannot be overridden by the user; the '!' is removed
 * once the lists are merged.
 *
 * @param alpp used to return error messages
 * @param ostream the function every error message is printed with as well
 * @return 0 on success, -1 on an error
 *
 * @note Not MT safe: it replaces #task_config, the caller holds qtask_mutex.
 */
static int init_qtask_config(ocs::tom::ListPtr<ocs::tom::AN> *alpp, print_func_t ostream) {
   DENTER(TOP_LAYER);

   struct passwd *pwd;
   std::string fname;
   FILE *fp;
   ocs::tom::ListPtr<ocs::tom::CF> clp_cluster;
   ocs::tom::ListPtr<ocs::tom::CF> clp_user;
   const char *task_name;
   struct passwd pw_struct{};
   std::vector<char> pw_buffer;
   const char* user_name = component_get_username();
   const char* cell_root = bootstrap_get_cell_root();

   /* cell global settings */
   fname = std::string(cell_root) + "/common/qtask";

   if (!(fp = fopen(fname.c_str(), "r")) && errno != ENOENT) {
      std::string text;
      ocs::uti::sprintf_assign(text, MSG_SGETEXT_CANT_OPEN_SS, fname.c_str(), ocs_strerror(errno));
      answer_list_add(alpp, text.c_str(), STATUS_EDISK, ANSWER_QUALITY_ERROR);
      (*ostream)("%s", text.c_str());
      goto Error;
   }
   if (fp) {
      /* read in config file */
      auto [read_ret, config] = read_config_list(fp, alpp, true, nullptr, RCL_NO_VALUE);
      clp_cluster = std::move(config);
      if (read_ret) {
         FCLOSE(fp);
         goto Error;
      }
      FCLOSE(fp);
   }

   /* skip tasknames containing '/' */
   for (auto cep = clp_cluster->front(); cep;) {
      const auto nxt = cep.next();
      if (strrchr(cep.get<CF_name>(), '/')) {
         clp_cluster->erase(cep);
      }
      cep = nxt;
   }

   pw_buffer.resize(get_pw_buffer_size());
   pwd = sge_getpwnam_r(user_name, &pw_struct, pw_buffer.data(), pw_buffer.size());

   /* user settings */
   if (pwd == nullptr) {
      std::string text;
      ocs::uti::sprintf_assign(text, MSG_USER_INVALIDNAMEX_S, user_name);
      answer_list_add(alpp, text.c_str(), STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR);
      (*ostream)("%s", text.c_str());
      goto Error;
   }
   if (!pwd->pw_dir) {
      std::string text;
      ocs::uti::sprintf_assign(text, MSG_USER_NOHOMEDIRFORUSERX_S, user_name);
      answer_list_add(alpp, text.c_str(), STATUS_EDISK, ANSWER_QUALITY_ERROR);
      (*ostream)("%s", text.c_str());
      goto Error;
   }
   fname = std::string(pwd->pw_dir) + "/.qtask";

   if (!(fp = fopen(fname.c_str(), "r")) && errno != ENOENT) {
      std::string text;
      ocs::uti::sprintf_assign(text, MSG_SGETEXT_CANT_OPEN_SS, fname.c_str(), ocs_strerror(errno));
      answer_list_add(alpp, text.c_str(), STATUS_EDISK, ANSWER_QUALITY_ERROR);
      (*ostream)("%s", text.c_str());
      goto Error;
   }
   if (fp) {
      /* read in config file */
      auto [read_ret, config] = read_config_list(fp, alpp, true, nullptr, RCL_NO_VALUE);
      clp_user = std::move(config);
      if (read_ret) {
         FCLOSE(fp);
         goto Error;
      }
      FCLOSE(fp);
   }

   /* skip tasknames containing '/' */
   for (auto cep = clp_user->front(); cep;) {
      const auto nxt = cep.next();
      if (strrchr(cep.get<CF_name>(), '/')) {
         clp_user->erase(cep);
      }
      cep = nxt;
   }

   /* merge contents of user list into cluster list */
   for (auto cep = clp_user->front(); cep;) {
      const auto next = cep.next();
      task_name = cep.get<CF_name>();

      /* build task name with leading '!' for search operation */
      const std::string ro_task_name = std::string("!") + task_name;

      if (clp_cluster->find_first<CF_name>(ro_task_name.c_str())) {
         /* do not override cluster global task entry */
         clp_user->erase(cep);
      } else if (const auto cep_dest = clp_cluster->find_first<CF_name>(task_name)) {
         /* override cluster global task entry */
         cep_dest.set<CF_value>(cep.get<CF_value>());
         clp_user->erase(cep);
      } else {
         /* no entry in cluster global task list
            use entry from user task list */
         auto user_entry = clp_user->extract(cep);
         if (!clp_cluster) {
            clp_cluster = ocs::tom::ListPtr<ocs::tom::CF>::create("cluster config");
         }
         clp_cluster->push_back(std::move(user_entry));
      }

      cep = next;
   }
   clp_user.reset();


   ocs::tom::free_raw_list(task_config);
   {
      // task_config is a process-lifetime global, so it holds the list raw
      const auto tasks = *clp_cluster;
      task_config = clp_cluster.release();

      /* remove leading '!' from command names */
      for (const auto cep : tasks) {
         task_name = cep.get<CF_name>();
         if (task_name[0] == '!') {
            // copy first: task_name points into the attribute that is replaced
            const std::string t{&task_name[1]};
            cep.set<CF_name>(t.c_str());
         }
      }
   }

   DRETURN(0);

FCLOSE_ERROR:
Error:
   clp_cluster.reset();
   clp_user.reset();
   DRETURN(-1);
}

/**
 * @brief Get args for a qtask entry
 *
 * This function reads the qtask files and returns an array of args for the
 * given qtask entry.  Calling this function will initialize the qtask
 * framework, if it has not already been initialized.
 *
 * @param taskname The name of the entry for which to look in the qtask files
 * @param answer_list For returning error information
 *
 * @return the args of the given qtask entry, empty when there is no such entry, when it has no value or
 *         on an error
 *
 * @note MT-NOTE: sge_get_qtask_args() is MT safe with respect to itself, but it is
 *       not thread safe to use this function in conjuction with the
 *       init_qtask_config() function or accessing the
 *       task_config global variable.
 */
static std::vector<std::string> sge_get_qtask_args(const char *taskname,
                                                  ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (mode_verbose) {
      fprintf(stderr, "sge_get_qtask_args(taskname = %s)\n", taskname);
   }

   /* If the task_config has not been filled yet, fill it.  We call
    * init_qtask_config() because we don't need to setup
    * the GDI.  We just need the qtask arguments. */
   /* We lock this part because multi-threaded DRMAA apps can have problems
    * here.  Once we're past this part, qtask_config's read-only, so we don't
    * have any more problems. */
   {
      ocs::uti::ScopedMutex qtask_lock("qtask_mutex", &qtask_mutex);

      if (task_config == nullptr) {
         /* Just using printf here since we don't really have an exciting function
          * like xprintf to pass in.  This was really meant for use with qtsch. */
         if (init_qtask_config(answer_list, (print_func_t)printf) != 0) {
            qtask_lock.unlock();
            DRETURN(std::vector<std::string>());
         }
      }
   }

   // task_config is a process-lifetime global held raw, read through a checked handle
   const auto task = ocs::tom::ConstList<ocs::tom::CF>(task_config).find_first<CF_name>(taskname);
   if (task == nullptr) {
      DRETURN(std::vector<std::string>());
   }

   DRETURN(sge_parse_args(task.get<CF_value>()));
}

/**
 * @brief Initialize DRMAA API library
 *
 * Initialize DRMAA API library and create a new DRMAA Session. 'Contact'
 * is an implementation dependent string which may be used to specify
 * which DRM system to use. This routine must be called before any other
 * DRMAA calls, except for drmaa_version(). If 'contact' is nullptr, the default
 * DRM system will be used.  If 'contact' is not nullptr, it is parsed for a
 * list of semi-colon separated name=value strings.  The currently supported
 * list of strings is:
 *    session -- the id of the session to which to reconnect
 *
 * Initializes internal data structures and registers
 * with qmaster using the event client mechanisms.
 *
 * @param[in]  contact         contact string
 * @param[out] error_diagnosis diagnosis buffer
 * @param[in]  error_diag_len  diagnosis buffer length
 *
 * @note An earlier version parametrized the session through the environment
 *       variable `SGE_SESSION_KEY`, to avoid changing the link interface of
 *       the library. That is gone - the session id is passed in the contact
 *       string, as above.
 *
 * @return DRMAA_ERRNO_SUCCESS on success otherwise DRMAA_ERRNO_INVALID_CONTACT_STRING, DRMAA_ERRNO_ALREADY_ACTIVE_SESSION, or DRMAA_ERRNO_DEFAULT_CONTACT_STRING_ERROR.
 *
 * @note MT-NOTE: drmaa_init() is MT safe
 */
int drmaa_init(const char *contact, char *error_diagnosis,
               size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int ret;
   std::string session_key_out;
   std::optional<std::string> session_key_in;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   /* Disable profiling for DRMAA clients. */
   sge_prof_set_enabled(false);

   ret = drmaa_parse_contact_string(contact, session_key_in);

   if (ret != DRMAA_ERRNO_SUCCESS) {
      const char *text = drmaa_strerror(ret);
      diag.assign(text != nullptr ? text : "");

      DRETURN(ret);
   }

   // japi_init() returns the session key in session_key_out, the session keeps its own copy (CS-3364)
   ret = japi_init(contact, session_key_in ? session_key_in->c_str() : nullptr, session_key_out, DRMAA, true,
                   nullptr, diag);

   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag was set in japi_init() */
      DRETURN(ret);
   }

   DRETURN(DRMAA_ERRNO_SUCCESS);
}

/**
 * @brief Parses the contact string
 *
 * If the contact string is non-nullptr and non-empty, this function will parse
 * it, looking for specific flags.  The current set of supported flags is:
 *
 * @param contact The contact string to be parsed
 * @param[out] session receives the value of the last `session` flag; left as it is when there is none
 * @return DRMAA error code
 *
 * @note MT-NOTES: drmaa_parse_contact_string() is MT safe
 */
static int drmaa_parse_contact_string(const char *contact, std::optional<std::string> &session) {
   DENTER(TOP_LAYER);

   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   if (contact != nullptr) {
      ocs::uti::Tokenizer tok{contact, "="};
      /* First look for the = sign to find the name. */
      while (const auto token = tok.next("=")) {
         /* Then look for the ; to find the value. */
         const auto str = tok.next(";");

         if (!str) {
            /* If there is no value, that means that the search for = did not find an
             * = and so returned the remainder of the string.  In this case,
             * the contact string is malformed. */
             drmaa_errno = DRMAA_ERRNO_INVALID_ARGUMENT;
         }
         else if (token->size() == sizeof("session") - 1 &&
                  strncasecmp(token->data(), "session", sizeof("session") - 1) == 0) {
            session = std::string(*str);
         }
         else {
            /* Invalid name. */
            drmaa_errno = DRMAA_ERRNO_INVALID_ARGUMENT;
         }
      }
   }

   DRETURN(drmaa_errno);
}


/**
 * @brief Shutdown DRMAA API library
 *
 * Disengage from DRMAA library and allow the DRMAA library to perform
 * any necessary internal clean up.
 * This routine ends this DRMAA Session, but does not effect any jobs (e.g.,
 * queued and running jobs remain queued and running).
 *
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length env var SGE_KEEP_SESSION - dirty input interface to make sessions restartable without actually changing DRMAA library link interface. If set the session is not cleaned up (default), otherwise it is closed.
 *
 * @return DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_DRMS_EXIT_ERROR or DRMAA_ERRNO_NO_ACTIVE_SESSION.
 *
 * @note MT-NOTE: drmaa_exit() is MT safe
 */
int drmaa_exit(char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int drmaa_errno;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   drmaa_errno = japi_exit(JAPI_EXIT_NO_FLAG, diag);

   // It should not be necessary to call cl_com_cleanup_commlib(),
   // as it should be called by the gdi_default_exit_func() installed by the ocs::gdi::ClientBase.
   // But valgrind reports it as Leak_PossiblyLost.
   // Apparently the gdi_default_exit_func() is not called in case of libdrmaa.
   cl_com_cleanup_commlib();

   DRETURN(drmaa_errno);
}

/**
 * @brief Allocate a new job template
 *
 * Allocate a new job template.
 *
 * @param jtp The new job template
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE or DRMAA_ERRNO_INTERNAL_ERROR.
 *
 * @note MT-NOTE: drmaa_allocate_job_template() is MT safe
 */
int drmaa_allocate_job_template(drmaa_job_template_t **jtp, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if (jtp == nullptr) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   // the owners in the template start empty, a list is created with its first attribute
   *jtp = new drmaa_job_template_t{};

   DRETURN(DRMAA_ERRNO_SUCCESS);
}

/**
 * @brief Deallocate a job template
 *
 * Deallocate a job template. This routine has no effect on jobs.
 *
 * @param jt job template to be deleted
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE or DRMAA_ERRNO_INTERNAL_ERROR.
 *
 * @note MT-NOTE: drmaa_delete_job_template() is MT safe
 */
int drmaa_delete_job_template(drmaa_job_template_t *jt, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   // the buffer is bound with error_diag_len, not error_diag_len + 1 as everywhere else: one character less
   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len);
   std::string &diag = diag_buffer.text();

   if (jt == nullptr) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   // the owners in the template free its lists
   delete jt;
   DRETURN(DRMAA_ERRNO_SUCCESS);
}


/**
 * @brief Append a string to a string vector that iterates over strings
 *
 * The vector's list is created with its first string, with the name and the
 * hash tables the free emplace_back() gave a list it created, so a vector
 * without strings keeps no list.
 *
 * @param vector the string vector, of iterator type JAPI_ITERATOR_STRINGS
 * @param name the string, not nullptr
 * @throw ocs::RuntimeException or ocs::tom::ListCoreError if there is no memory, where the free emplace_back()
 *        gave an empty handle
 */
static void ocs_drmaa_string_vector_append(drmaa_attr_names_t *vector, const char *name) {
   auto &strings = vector->it.si.strings;
   if (!strings) {
      strings = ocs::tom::List<ocs::tom::ST>::from_typed(ocs::tom::ListPtr<ocs::tom::ST>::create("").release());
   }
   strings.emplace_back<ST_name>(name);
}

/**
 * @brief Returns values in 'name' as string vector
 *
 * @param name the nullptr terminated array of strings
 *
 * The vector goes back to a C caller of the DRMAA API, so no exception may leave
 * it: without memory the vector is freed and nullptr returned, as before.
 *
 * @return The string vector as it is used for DRMAA, nullptr on an error (also without memory)
 *
 * @note MT-NOTES: drmaa_fill_string_vector() is MT safe
 */
static drmaa_attr_names_t *drmaa_fill_string_vector(const char *name[]) {
   DENTER(TOP_LAYER);

   drmaa_attr_names_t *vector;
   int  i;

   /* allocate iterator */
   if (!(vector=(drmaa_attr_names_t *)japi_allocate_string_vector(JAPI_ITERATOR_STRINGS))) {
      DRETURN(nullptr);
   }

   try {
      for (i=0; name[i]; i++) {
         DPRINTF("adding \"%s\"\n", name[i]);
         ocs_drmaa_string_vector_append(vector, name[i]);
      }
   } catch (const ocs::RuntimeException &) {
      // no memory: no exception crosses the C API of libdrmaa
      japi_delete_string_vector(reinterpret_cast<drmaa_attr_values_t *>(vector));
      DRETURN(nullptr);
   }

   /* initialize iterator */
   vector->it.si.next_pos = vector->it.si.strings.front();

   DRETURN(vector);
}

/**
 * @brief Checks if given attribute is supported
 *
 * Checks if the attribute "name" is supported by the DRM-System and DRMAA.
 *
 * @param name name of the attribute
 * @param vector true:  attribute is a vector attribute. false: attribute is a scalar attribute.
 * @param diag error info
 *
 * @return DRMAA_ERRNO_SUCCESS if attribute is supported, DRMAA_ERRNO_INVALID_ARGUMENT if attribute is not supported.
 *
 * @note MT-NOTE: drmaa_is_attribute_supported() is MT safe
 */
static int drmaa_is_attribute_supported(const char *name, bool vector, std::string &diag) {
   DENTER(TOP_LAYER);

   int ret;
   drmaa_attr_names_t *p_attr;

   if( vector ) {
      p_attr = drmaa_fill_supported_vector_attributes(diag);
   } else {
      p_attr = drmaa_fill_supported_nonvector_attributes(diag);
   }

   if (p_attr->it.si.strings.find_first<ST_name>(name)) {
      DPRINTF("Attribute %s is supported\n", name);
      ret = DRMAA_ERRNO_SUCCESS;
   } else {
      DPRINTF("Attribute %s is not supported\n", name);
      ret = DRMAA_ERRNO_INVALID_ARGUMENT;
   }

   drmaa_release_attr_names(p_attr);
   DRETURN(ret);
}

/**
 * @brief Set non vector attribute in job template
 *
 * Adds ('name', 'value') pair to list of attributes in job template 'jt'.
 * Only non-vector attributes may be passed.
 *
 * @param jt job template
 * @param name name
 * @param value value
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_INVALID_ATTRIBUTE_FORMAT, DRMAA_ERRNO_INVALID_ARGUMENT, DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE, or DRMAA_ERRNO_CONFLICTING_ATTRIBUTE_VALUES
 *
 * @note MT-NOTE: drmaa_set_attribute() is MT safe
 */
int drmaa_set_attribute(drmaa_job_template_t *jt, const char *name, const char *value,
                        char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::VA> ep = nullptr;
   int       ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if (!name || !value || jt == nullptr) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   ret = drmaa_is_attribute_supported(name, false, diag);
   if (ret == DRMAA_ERRNO_SUCCESS) {
      /* verify value */

      /* join files must be either 'y' or 'n' */
      if (!strcmp(name, DRMAA_JOIN_FILES)) {
         if (strlen(value)!=1 || (value[0] != 'y' && value[0] != 'n' )) {
            ocs::uti::sprintf_assign(diag, "attribute " SFQ " must be either " SFQ " or " SFQ "\n",
                                DRMAA_JOIN_FILES, "y", "n");
            DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
         }
      }

      /* submission state must be either active or hold */
      if (!strcmp(name, DRMAA_JS_STATE)) {
         if (strcmp(value, DRMAA_SUBMISSION_STATE_ACTIVE) &&
             strcmp(value, DRMAA_SUBMISSION_STATE_HOLD)) {
            ocs::uti::sprintf_assign(diag,
                                "attribute " SFQ " must be either " SFQ " or " SFQ "\n",
                                DRMAA_JS_STATE,
                                DRMAA_SUBMISSION_STATE_ACTIVE,
                                DRMAA_SUBMISSION_STATE_HOLD);
            DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
         }
      }

      /* transfer files must contain only 'e', 'i', and 'o'. */
      if (strcmp(name, DRMAA_TRANSFER_FILES) == 0) {
         int count = 0;

         for (count = 0; value[count] != '\0'; count++) {
            if ((value[count] != 'e') && (value[count] != 'i') &&
                (value[count] != 'o')) {
               ocs::uti::sprintf_assign(diag,
                                   "attribute " SFQ " must contain only 'e', 'i', and/or 'o'\n",
                                   DRMAA_TRANSFER_FILES);
               DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
            }
         }
      }

      /* add or replace attribute */
      if ((ep = jt->strings->find_first<VA_variable>(name))) {
         ep.set<VA_value>(value);
      } else {
         if (!jt->strings) {
            // the name and the hash tables the free emplace_back() gave a list it created
            jt->strings = ocs::tom::ListPtr<ocs::tom::VA>::create("");
         }
         ep = jt->strings->emplace_back<VA_variable>(name);
         ep.set<VA_value>(value);
      }
   }

   DRETURN(ret);
}


/**
 * @brief Return job template attribute value
 *
 * If 'name' is an existing non-vector attribute name in the job
 * template 'jt', then the value of 'name' is returned; otherwise,
 * DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE is returned.
 *
 * @param jt the job template
 * @param name the attribute name
 * @param value value buffer
 * @param value_len value buffer length
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE.
 *
 * @note MT-NOTE: drmaa_get_attribute() is MT safe
 */
int drmaa_get_attribute(drmaa_job_template_t *jt, const char *name, char *value,
                        size_t value_len, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   ocs::tom::ConstElement<ocs::tom::VA> va = nullptr;
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if ((value == nullptr) || (name == nullptr) || (jt == nullptr)) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   DrmaaBuffer val_buffer(value, value_len + 1);
   std::string &val = val_buffer.text();

   /* search name in string_vectors */
   if (!(va = jt->strings->find_first<VA_variable>(name))) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
   }

   const char *attribute_value = va.get<VA_value>();
   val.assign(attribute_value != nullptr ? attribute_value : "");
   DRETURN(DRMAA_ERRNO_SUCCESS);
}


/**
 * @brief Set vector attribute in job template
 *
 * Adds ('name', 'values') pair to list of vector attributes in job template
 * 'jt'. Only vector attributes may be passed.
 *
 * @param[in]  jt              job template
 * @param[in]  name            attribute name, one of the DRMAA_V_* names
 * @param[in]  value           nullptr terminated array of string values
 * @param[out] error_diagnosis diagnosis buffer
 * @param[in]  error_diag_len  diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_INVALID_ATTRIBUTE_FORMAT, DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE, DRMAA_ERRNO_CONFLICTING_ATTRIBUTE_VALUES.
 *
 * @note MT-NOTE: drmaa_set_vector_attribute() is MT safe
 */
int drmaa_set_vector_attribute(drmaa_job_template_t *jt, const char *name,
                               const char *value[], char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::NSV> ep;
   int i;
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if (!jt || !name || !value ) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   if (drmaa_is_attribute_supported(name, true, diag)!=DRMAA_ERRNO_SUCCESS) {
      DPRINTF("setting not supported attribute \"%s\"\n", name);
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   if ((ep = jt->string_vectors->find_first<NSV_name>(name)) != nullptr) {
      ep.set<NSV_strings>(nullptr);
   }
   else {
      if (!jt->string_vectors) {
         // the name and the hash tables the free emplace_back() gave a list it created
         jt->string_vectors = ocs::tom::ListPtr<ocs::tom::NSV>::create("");
      }
      ep = jt->string_vectors->emplace_back<NSV_name>(name);
   }

   auto lp = ocs::tom::ListPtr<ocs::tom::ST>::create(nullptr);
   for (i=0; value[i] != nullptr; i++) {
      auto sep = ocs::tom::ElementPtr<ocs::tom::ST>::create();
      sep->set<ST_name>(value[i]);
      lp->push_back(std::move(sep));
   }
   ep.set<NSV_strings>(std::move(lp));

   DRETURN(DRMAA_ERRNO_SUCCESS);
}


/**
 * @brief Return attributes values of a vector attribute
 *
 * If 'name' is an existing vector attribute name in the job template 'jt',
 * then the values of 'name' are returned; otherwise, DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE
 * is returned.
 *
 * @param jt the job template
 * @param name the vector attribute name
 * @param values destination string vector
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE.
 *
 * @note MT-NOTE: drmaa_get_vector_attribute() is MT safe
 */
int drmaa_get_vector_attribute(drmaa_job_template_t *jt, const char *name,
                               drmaa_attr_values_t **values, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   ocs::tom::ConstElement<ocs::tom::NSV> nsv = nullptr;
   drmaa_attr_values_t *iter = nullptr;
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if ((values == nullptr) || (name == nullptr) || (jt == nullptr)) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   /* search name in string_vectors */
   if (!(nsv = jt->string_vectors->find_first<NSV_name>(name))) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
   }

   /* allocate iterator */
   if (!(iter=japi_allocate_string_vector(JAPI_ITERATOR_STRINGS))) {
      japi_standard_error(DRMAA_ERRNO_NO_MEMORY, diag);
      DRETURN(DRMAA_ERRNO_NO_MEMORY);
   }

   /* copy job template attributes into iterator */
   iter->it.si.strings = ocs::tom::List<ocs::tom::ST>::from_typed(nsv.get<NSV_strings>().clone().release());
   if (!iter->it.si.strings) {
      japi_delete_string_vector(iter);
      japi_standard_error(DRMAA_ERRNO_NO_MEMORY, diag);
      DRETURN(DRMAA_ERRNO_NO_MEMORY);
   }

   /* initialize iterator */
   iter->it.si.next_pos = iter->it.si.strings.front();

   *values = iter;

   DRETURN(DRMAA_ERRNO_SUCCESS);
}


/**
 * @brief Return supported job template attributes
 *
 * Returns the set of supported attribute names whose associated
 * value type is String. This set will include supported DRMAA reserved
 * attribute names and native attribute names.
 *
 * @param values String vector containing names of supported attributes
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success
 *
 * @note MT-NOTE: drmaa_get_attribute_names() is MT safe
 */
int drmaa_get_attribute_names(drmaa_attr_names_t **values, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int                ret;
   drmaa_attr_names_t *iter;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   if (!(iter=drmaa_fill_supported_nonvector_attributes(diag))) {
      japi_standard_error(DRMAA_ERRNO_NO_MEMORY, diag);
      DRETURN(DRMAA_ERRNO_NO_MEMORY);
   }

   *values = iter;

   DRETURN(DRMAA_ERRNO_SUCCESS);
}


/**
 * @brief Return supported job template vector
 *
 * Returns the set of supported attribute names whose associated
 * value type is String Vector.  This set will include supported DRMAA reserved
 * attribute names and native attribute names.
 *
 * @param values String vector containing names of supported vector attributes
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success
 *
 * @note MT-NOTE: drmaa_get_vector_attribute_names() is MT safe
 */
int drmaa_get_vector_attribute_names(drmaa_attr_names_t **values, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   drmaa_attr_names_t *iter = nullptr;
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      DRETURN(ret);
   }

   if (!(iter=drmaa_fill_supported_vector_attributes(diag))) {
      japi_standard_error(DRMAA_ERRNO_NO_MEMORY, diag);
      DRETURN(DRMAA_ERRNO_NO_MEMORY);
   }

   *values = iter;

   DRETURN(DRMAA_ERRNO_SUCCESS);
}

/**
 * @brief Submit a job
 *
 * Submit a job with attributes defined in the job template 'jt'.
 * The job identifier 'job_id' is a printable, nullptr terminated string,
 * identical to that returned by the underlying DRM system.
 *
 * @param jt the job template
 * @param job_id buffer for resulting jobid
 * @param job_id_len size of job_id buffer
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_TRY_LATER, DRMAA_ERRNO_DENIED_BY_DRM, DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE, or DRMAA_ERRNO_AUTH_FAILURE.
 *
 * @note MT-NOTE: drmaa_run_job() is MT safe
 */
int drmaa_run_job(char *job_id, size_t job_id_len, const drmaa_job_template_t *jt,
                  char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if ((job_id == nullptr) || (jt == nullptr)) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   /* per thread initialization */
   drmaa_errno = japi_was_init_called(diag);
   if( drmaa_errno != DRMAA_ERRNO_SUCCESS ) {
      /* diag written by japi_was_init_called() */
      DRETURN(drmaa_errno);
   }

   DrmaaBuffer jobid_buffer(job_id, job_id_len + 1);
   std::string &jobid = jobid_buffer.text();

   /* convert DRMAA job template into Cluster Scheduler job template */
   auto [convert_errno, sge_job_template] = drmaa_job2sge_job(jt, 0, 1, 1, 1, diag);
   if ((drmaa_errno = convert_errno) != DRMAA_ERRNO_SUCCESS) {
      /* diag written by drmaa_job2sge_job() */
      DRETURN(drmaa_errno);
   }

   drmaa_errno = japi_run_job(jobid, sge_job_template, diag);
   sge_job_template.reset();

   DRETURN(drmaa_errno);
}

/**
 * @brief Submit a bulk of jobs
 *
 * Submit a set of parametric jobs, dependent on the implied loop index, each
 * with attributes defined in the job template 'jt'.
 * The job identifiers 'job_ids' are all printable,
 * nullptr terminated strings, identical to those returned by the underlying
 * DRM system. Nonnegative loop bounds are mandated to avoid file names
 * that start with minus sign like command line options.
 * The special index placeholder is a DRMAA defined string
 * drmaa_incr_ph == $incr_pl$
 * that is used to construct parametric job templates.
 * For example:
 * drmaa_set_attribute(pjt, "stderr", drmaa_incr_ph + ".err" ); (C++/java string syntax used)
 *
 * @param jt The job template.
 * @param start Start index
 * @param end End index
 * @param incr Increment
 * @param jobids returns vector of job ids
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_TRY_LATER, DRMAA_ERRNO_DENIED_BY_DRM, DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE, or DRMAA_ERRNO_AUTH_FAILURE.
 *
 * @note MT-NOTE: drmaa_run_bulk_jobs() is MT safe
 */
int drmaa_run_bulk_jobs(drmaa_job_ids_t **jobids, const drmaa_job_template_t *jt,
                        int start, int end, int incr, char *error_diagnosis, size_t error_diag_len) {
   DENTER(TOP_LAYER);

   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if ((jobids == nullptr) || (jt == nullptr) || (start < 1) || (end < 1) ||
       (incr < 1) || (end < start)) {
      japi_standard_error(DRMAA_ERRNO_INVALID_ARGUMENT, diag);
      DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
   }

   /* per thread initialization */
   drmaa_errno = japi_was_init_called(diag);
   if( drmaa_errno != DRMAA_ERRNO_SUCCESS ) {
      /* diag written by japi_was_init_called() */
      DRETURN(drmaa_errno);
   }

   /* convert DRMAA job template into Cluster Scheduler job template */
   auto [convert_errno, sge_job_template] = drmaa_job2sge_job(jt, 1, start, end, incr, diag);
   drmaa_errno = convert_errno;
   if (drmaa_errno != DRMAA_ERRNO_SUCCESS) {
      /* diag written by drmaa_job2sge_job() */
      DRETURN(drmaa_errno);
   }

   drmaa_errno = japi_run_bulk_jobs((drmaa_attr_values_t **)jobids, sge_job_template,
                                    start, end, incr, diag);
   sge_job_template.reset();

   DRETURN(drmaa_errno);
}

/**
 * @brief Start, stop, restart, or kill jobs
 *
 * Start, stop, restart, or kill the job identified by 'job_id'.
 * If 'job_id' is DRMAA_JOB_IDS_SESSION_ALL, then this routine
 * acts on all jobs *submitted* during this DRMAA session.
 * The legal values for 'action' and their meanings are:
 * DRMAA_CONTROL_SUSPEND: stop the job,
 * DRMAA_CONTROL_RESUME: (re)start the job,
 * DRMAA_CONTROL_HOLD: put the job on-hold,
 * DRMAA_CONTROL_RELEASE: release the hold on the job, and
 * DRMAA_CONTROL_TERMINATE: kill the job.
 * This routine returns once the action has been acknowledged by
 * the DRM system, but does not necessarily wait until the action
 * has been completed.
 *
 * @param jobid job id or DRMAA_JOB_IDS_SESSION_ALL
 * @param action a DRMAA_CONTROL_* value
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return DRMAA error codes DRMAA_ERRNO_SUCCESS DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE DRMAA_ERRNO_AUTH_FAILURE DRMAA_ERRNO_RESUME_INCONSISTENT_STATE DRMAA_ERRNO_SUSPEND_INCONSISTENT_STATE DRMAA_ERRNO_HOLD_INCONSISTENT_STATE DRMAA_ERRNO_RELEASE_INCONSISTENT_STATE DRMAA_ERRNO_INVALID_JOB
 *
 * @note MT-NOTE: drmaa_control() is MT safe
 */
int drmaa_control(const char *jobid, int action, char *error_diagnosis, size_t error_diag_len) {
   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   return japi_control(jobid, action, diag);
}

/**
 * @brief Synchronize with jobs to finish
 *
 * Wait until all jobs specified by 'job_ids' have finished
 * execution. If 'job_ids' is DRMAA_JOB_IDS_SESSION_ALL, then this routine
 * waits for all jobs *submitted* during this DRMAA session. To prevent
 * blocking indefinitely in this call the caller could use timeout specifying
 * after how many seconds to time out in this call.
 * If the call exits before timeout all the jobs have been waited on
 * or there was an interrupt.
 * If the invocation exits on timeout, the return code is DRMAA_ERRNO_EXIT_TIMEOUT.
 * The caller should check system time before and after this call
 * in order to check how much time has passed.
 * Dispose parameter specifies how to treat reaping information:
 * True=1 "fake reap", i.e. dispose of the rusage data
 * False=0 do not reap
 *
 * @param[in]  job_ids         nullptr terminated list of job ids to wait for,
 *                             or a list whose only entry is
 *                             DRMAA_JOB_IDS_SESSION_ALL
 * @param[in]  timeout         timeout in seconds,
 *                             #DRMAA_TIMEOUT_WAIT_FOREVER for infinite waiting
 *                             or #DRMAA_TIMEOUT_NO_WAIT to return immediately
 * @param[in]  dispose         Whether job finish information shall be reaped
 *                             (1) or not (0)
 * @param[out] error_diagnosis diagnosis buffer
 * @param[in]  error_diag_len  diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE, DRMAA_ERRNO_AUTH_FAILURE, DRMAA_ERRNO_EXIT_TIMEOUT, or DRMAA_ERRNO_INVALID_JOB.
 *
 * @note MT-NOTE: drmaa_synchronize() is MT safe
 */
int drmaa_synchronize(const char *job_ids[], signed long timeout, int dispose,
                      char *error_diagnosis, size_t error_diag_len) {
   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   return japi_synchronize(job_ids, timeout, dispose ? true : false,
                           diag);
}

/**
 * @brief Wait for job
 *
 * This routine waits for a job with job_id to fail or finish execution. Passing a special string
 * DRMAA_JOB_IDS_SESSION_ANY instead job_id waits for any job. If such a job was
 * successfully waited its job_id is returned as a second parameter. This routine is
 * modeled on wait3 POSIX routine. To prevent
 * blocking indefinitely in this call the caller could use timeout specifying
 * after how many seconds to time out in this call.
 * If the call exits before timeout the job has been waited on
 * successfully or there was an interrupt.
 * If the invocation exits on timeout, the return code is DRMAA_ERRNO_EXIT_TIMEOUT.
 * The caller should check system time before and after this call
 * in order to check how much time has passed.
 * The routine reaps jobs on a successful call, so any subsequent calls
 * to drmaa_wait should fail returning an error DRMAA_ERRNO_INVALID_JOB meaning
 * that the job has been already reaped. This error is the same as if the job was
 * unknown. Failing due to an elapsed timeout has an effect that it is possible to
 * issue drmaa_wait multiple times for the same job_id.
 *
 * @param[in]  job_id          jobid we are waiting for, or
 *                             DRMAA_JOB_IDS_SESSION_ANY
 * @param[in]  timeout         timeout in seconds,
 *                             #DRMAA_TIMEOUT_WAIT_FOREVER for infinite waiting
 *                             or #DRMAA_TIMEOUT_NO_WAIT to return immediately
 * @param[out] job_id_out      returns the job id of the job waited for - on
 *                             success
 * @param[in]  job_id_out_len  size of the `job_id_out` buffer, at least
 *                             #DRMAA_JOBNAME_BUFFER
 * @param[out] stat            returns the exit status of the job, to be
 *                             decoded with drmaa_wifexited() and friends
 * @param[out] rusage          returns the resource usage of the job run
 * @param[out] error_diagnosis diagnosis buffer on error
 * @param[in]  error_diag_len  diagnosis buffer length on error
 *
 * @return DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_EXIT_TIMEOUT No job end within specified time. DRMAA_ERRNO_INVALID_JOB The job id specified was invalid or DRMAA_JOB_IDS_SESSION_ANY has been specified and all jobs of this session have already finished. DRMAA_ERRNO_NO_ACTIVE_SESSION No active session. DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE DRMAA_ERRNO_AUTH_FAILURE
 *
 * @note MT-NOTE: drmaa_wait() is MT safe
 */
int drmaa_wait(const char *job_id, char *job_id_out, size_t job_id_out_len,
               int *stat, signed long timeout, drmaa_attr_values_t **rusage,
               char *error_diagnosis, size_t error_diag_len) {
   int ev;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   DrmaaBuffer waited_job_buffer(job_id_out, job_id_out_len + 1);
   std::string &waited_job = waited_job_buffer.text();

   return japi_wait(job_id, waited_job, stat, timeout,
                    JAPI_JOB_FINISH, &ev, rusage, diag);
}


/**
 * @brief Get job status
 *
 * Get the program status of the job identified by 'job_id'.
 * The possible values returned in 'remote_ps' and their meanings are:
 * DRMAA_PS_UNDETERMINED = 00H : process status cannot be determined,
 * DRMAA_PS_QUEUED_ACTIVE = 10H : job is queued and active,
 * DRMAA_PS_SYSTEM_ON_HOLD = 11H : job is queued and in system hold,
 * DRMAA_PS_USER_ON_HOLD = 12H : job is queued and in user hold,
 * DRMAA_PS_USER_SYSTEM_ON_HOLD = 13H : job is queued and in user and system hold,
 * DRMAA_PS_RUNNING = 20H : job is running,
 * DRMAA_PS_SYSTEM_SUSPENDED = 21H : job is system suspended,
 * DRMAA_PS_USER_SUSPENDED = 22H : job is user suspended,
 * DRMAA_PS_USER_SYSTEM_SUSPENDED = 23H : job is user and system suspended,
 * DRMAA_PS_DONE = 30H : job finished normally, and
 * DRMAA_PS_FAILED = 40H : job finished, but failed.
 *
 * @param job_id Job id of job to retrieve status.
 * @param remote_ps One of the DRMAA_PS_* constants.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return returns DRMAA_ERRNO_SUCCESS on success, otherwise DRMAA_ERRNO_DRM_COMMUNICATION_FAILURE, DRMAA_ERRNO_AUTH_FAILURE, or DRMAA_ERRNO_INVALID_JOB.
 *
 * @note MT-NOTE: drmaa_job_ps() is MT safe
 */
int drmaa_job_ps(const char *job_id, int *remote_ps, char *error_diagnosis, size_t error_diag_len) {
   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   return japi_job_ps(job_id, remote_ps, diag);
}


/**
 * @brief Has job terminated normally?
 *
 * Evaluates into 'exited' a non-zero value if stat was returned for a job
 * that terminated normally. A zero value can also indicate that altough the
 * job has terminated normally an exit status is not available or that it is
 * not known whether the job terminated normally. In both cases drmaa_wexitstatus()
 * will not provide exit status information. A non-zero 'exited' value indicates
 * more detailed diagnosis can be provided by means of drmaa_wifsignaled(),
 * drmaa_wtermsig() and drmaa_wcoredump().
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param exited Returns 0 or 1.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wifexited() is MT safe
 */
int drmaa_wifexited(int *exited, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   return japi_wifexited(exited, stat, diag);
}

/**
 * @brief Return job exit status
 *
 * If the OUT parameter 'exited' of drmaa_wifexited() is non-zero, this function
 * evaluates into 'exit_code' the exit code that the job passed to _exit()
 * (see exit(2)) or exit(3C), or the value that the child process returned from main.
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param exit_status Exit status.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wexitstatus() is MT safe
 */
int drmaa_wexitstatus(int *exit_status, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   return japi_wexitstatus(exit_status, stat, diag);
}

/**
 * @brief Has job terminated due to a signal?
 *
 * Evaluates into 'signaled' a non-zero value if status was returned for a job
 * that terminated due to the receipt of a signal. A zero value can also indicate
 * that altough the job has terminated due to the receipt of a signal the signal
 * is not available or that it is not known whether the job terminated due to the
 * receipt of a signal. In both cases drmaa_wtermsig() will not provide signal
 * information.
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param signaled Returns 0 or 1.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wifsignaled() is MT safe
 */
int drmaa_wifsignaled(int *signaled, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   return japi_wifsignaled(signaled, stat, diag);
}

/**
 * @brief Return signal that caused job termination
 *
 * If the OUT parameter 'signaled' of drmaa_wifsignaled(stat) is non-zero,
 * this function evaluates into signal a string representation of the signal that
 * caused the termination of the job. For signals declared by POSIX, the symbolic
 * names are returned (e.g., SIGABRT, SIGALRM). For signals not declared by POSIX,
 * any other string may be returned.
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param signal Signal string buffer.
 * @param signal_len Signal string buffer lenght.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wifsignaled() is MT safe
 */
int drmaa_wtermsig(char *signal, size_t signal_len, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   DrmaaBuffer sig_buffer(signal, signal_len + 1);
   std::string &sig = sig_buffer.text();

   return japi_wtermsig(sig, stat, diag);
}


/**
 * @brief Was a core image created
 *
 * If the OUT parameter 'signaled' of drmaa_wifsignaled(stat) is non-zero,
 * this function evaluates into 'core_dumped' a non-zero value if a core image
 * of the terminated job was created.
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param core_dumped Returns 0 or 1.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wcoredump() is MT safe
 */
int drmaa_wcoredump(int *core_dumped, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   return japi_wifcoredump(core_dumped, stat, diag);
}


/**
 * @brief Did the job ever run?
 *
 * Evaluates into 'aborted' a non-zero value if 'stat' was returned for
 * a job that ended before entering the running state.
 *
 * @param stat The stat value returned by drmaa_wait()
 * @param aborted Returns 0 or 1.
 * @param error_diagnosis diagnosis buffer
 * @param error_diag_len diagnosis buffer length
 *
 * @return Returns DRMAA_ERRNO_SUCCESS on success.
 *
 * @note MT-NOTE: drmaa_wifaborted() is MT safe
 */
int drmaa_wifaborted(int *aborted, int stat, char *error_diagnosis, size_t error_diag_len) {
   int ret = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   ret = japi_was_init_called(diag);
   if (ret != DRMAA_ERRNO_SUCCESS) {
      /* diag written by japi_was_init_called() */
      return ret;
   }

   return japi_wifaborted(aborted, stat, diag);
}

/**
 * @brief Convert DRMAA error codes into string representation
 *
 * Returns readable text version of errno (constant string)
 *
 * @param drmaa_errno DRMAA errno number.
 *
 * @return Returns string representation of errno.
 *
 * @note MT-NOTE: drmaa_strerror() is MT safe
 */
const char *drmaa_strerror(int drmaa_errno) {
   return japi_strerror(drmaa_errno);
}


/**
 * @brief Get next entry from attribute name vector
 *
 * Returns the next entry from attribute value vector.
 *
 * @param values The attribute value vector.
 * @param value Buffer for the entry.
 * @param value_len Buffer length.
 *
 * @return DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE if no more entries or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_next_attr_value() is MT safe
 */
int drmaa_get_next_attr_value(drmaa_attr_values_t *values, char *value, size_t value_len) {
   DrmaaBuffer val_buffer(value, value_len + 1);
   std::string &val = val_buffer.text();

   return japi_string_vector_get_next(values, val);
}


/**
 * @brief Get next entry from attribute name vector
 *
 * Returns the next entry from attribute name vector.
 *
 * @param values The attribute name vector.
 * @param value Buffer for the entry.
 * @param value_len Buffer length.
 *
 * @return DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE if no more entries or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_next_attr_name() is MT safe
 */
int drmaa_get_next_attr_name(drmaa_attr_names_t *values, char *value, size_t value_len) {
   DrmaaBuffer val_buffer(value, value_len + 1);
   std::string &val = val_buffer.text();

   return japi_string_vector_get_next((drmaa_attr_values_t*)values, val);
}


/**
 * @brief Get next entry from job id vector
 *
 * Returns the next entry from job id vector.
 *
 * @param values The job id name vector.
 * @param value Buffer for the entry.
 * @param value_len Buffer length.
 *
 * @return DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE if no more entries or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_next_job_id() is MT safe
 */
int drmaa_get_next_job_id(drmaa_job_ids_t *values, char *value, size_t value_len) {
   DrmaaBuffer val_buffer(value, value_len + 1);
   std::string &val = val_buffer.text();

   return japi_string_vector_get_next((drmaa_attr_values_t*)values, val);
}

/**
 * @brief Get the number of entries in the vector
 *
 * Get the number of entries in the name vector.
 *
 * @param[in]  values The attribute name vector
 * @param[out] size   Returns the number of entries
 *
 * @return DRMAA error code
 *
 * @note MT-NOTE: drmaa_get_num_attr_names() is MT safe
 */
int drmaa_get_num_attr_names(drmaa_attr_names_t *values, int *size) {
   return japi_string_vector_get_num((drmaa_attr_values_t*)values, size);
}

/**
 * @brief Get the number of entries in the vector
 *
 * Get the number of entries in the value vector.
 *
 * @param[in]  values The attribute value vector
 * @param[out] size   Returns the number of entries
 *
 * @return DRMAA error code
 *
 * @note MT-NOTE: drmaa_get_num_attr_values() is MT safe
 */
int drmaa_get_num_attr_values(drmaa_attr_values_t *values, int *size) {
   return japi_string_vector_get_num((drmaa_attr_values_t*)values, size);
}

/**
 * @brief Get the number of entries in the vector
 *
 * Get the number of entries in the id vector.
 *
 * @param[in]  values The job id vector
 * @param[out] size   Returns the number of entries
 *
 * @return DRMAA error code
 *
 * @note MT-NOTE: drmaa_get_num_job_ids() is MT safe
 */
int drmaa_get_num_job_ids(drmaa_job_ids_t *values, int *size) {
   return japi_string_vector_get_num((drmaa_attr_values_t*)values, size);
}

/**
 * @brief Release attribute value vector
 *
 * Release resources used by attribute value vector.
 *
 * @param values The attribute value vector.
 *
 * @note MT-NOTE: drmaa_release_attr_values() is MT safe
 */
void drmaa_release_attr_values(drmaa_attr_values_t *values) {
   japi_delete_string_vector(values);
}

/**
 * @brief Release attribute name vector
 *
 * Release resources used by attribute name vector.
 *
 * @param values The attribute name vector.
 *
 * @note MT-NOTE: drmaa_release_attr_names() is MT safe
 */
void drmaa_release_attr_names(drmaa_attr_names_t *values) {
   japi_delete_string_vector((drmaa_attr_values_t*)values);
}

/**
 * @brief Release job id vector
 *
 * Release resources used by job id vector.
 *
 * @param values The job id vector.
 *
 * @note MT-NOTE: drmaa_release_job_ids() is MT safe
 */
void drmaa_release_job_ids(drmaa_job_ids_t *values) {
   japi_delete_string_vector((drmaa_attr_values_t*)values);
}

/**
 * @brief Return DRM system information
 *
 * Returns SGE system information. The output contains the
 * DRM name and release information.
 *
 * @param drm_system Buffer for the DRM system name.
 * @param drm_system_len Buffer length.
 * @param error_diagnosis Buffer for error diagnosis information.
 * @param error_diag_len Buffer length.
 *
 * @return DRMAA_ERRNO_INTERNAL_ERROR on error or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_DRM_system() is MT safe
 */
int drmaa_get_DRM_system(char *drm_system, size_t drm_system_len,
                         char *error_diagnosis, size_t error_diag_len) {
   /* Since we will only ever support one DRM, namely SGE, it doesn't make any
    * difference whether drmaa_get_DRM_system() is called before or after
    * drmaa_init().  We will always return the same string. */
   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if (drm_system != nullptr) {
      DrmaaBuffer drm_buffer(drm_system, drm_system_len + 1);
      drmaa_errno = japi_get_drm_system(drm_buffer.text(), diag, DRMAA);
   }
/* This will change the previous behavior for this method, so we have to make it
 * specific to the new library version. */
   else {
      drmaa_errno = DRMAA_ERRNO_INVALID_ARGUMENT;
      japi_standard_error(drmaa_errno, diag);
   }

   return drmaa_errno;
}

/**
 * @brief Return DRMAA system information
 *
 * Returns SGE implementation information. The output is the same as that of
 * the drmaa_get_DRM_system() call.
 *
 * @param drmaa_impl Buffer for the DRMAA system name.
 * @param drmaa_impl_len Buffer length.
 * @param error_diagnosis Buffer for error diagnosis information.
 * @param error_diag_len Buffer length.
 *
 * @return DRMAA_ERRNO_INTERNAL_ERROR on error or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_DRMAA_implementation() is MT safe
 */
int drmaa_get_DRMAA_implementation(char *drmaa_impl, size_t drmaa_impl_len,
                                   char *error_diagnosis, size_t error_diag_len) {
   /* Since we will only ever support one DRM, namely SGE, it doesn't make any
    * difference whether drmaa_get_DRM_system() is called before or after
    * drmaa_init().  We will always return the same string. */
   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   /* Because the DRMAA implementation is inherently bound to the DRM version,
    * there is no need to distinguish between them. Version information can be
    * gotten from drmaa_version() and language information is self-evident. */
   drmaa_errno = drmaa_get_DRM_system(drmaa_impl, drmaa_impl_len,
                                      error_diagnosis, error_diag_len);

   return drmaa_errno;
}

/**
 * @brief Return current (session) contact information
 *
 * Return current (session) contact information.
 *
 * @param contact Buffer for contact string.
 * @param contact_len Buffer length.
 * @param error_diagnosis Buffer for error diagnosis information.
 * @param error_diag_len Buffer length.
 *
 * @return DRMAA_ERRNO_INTERNAL_ERROR on error or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_get_contact() is MT safe
 */
int drmaa_get_contact(char *contact, size_t contact_len,
                      char *error_diagnosis, size_t error_diag_len) {
   int drmaa_errno = DRMAA_ERRNO_SUCCESS;

   DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);
   std::string &diag = diag_buffer.text();

   if (contact != nullptr) {
      DrmaaBuffer con_buffer(contact, contact_len + 1);
      // as before, the contact is returned only to a caller that passes a diagnosis buffer as well
      if (error_diagnosis != nullptr) {
         drmaa_errno = japi_get_contact(con_buffer.text());
      }
   }
/* This will change the previous behavior for this method, so we have to make it
 * specific to the new library version. */
   else {
      drmaa_errno = DRMAA_ERRNO_INVALID_ARGUMENT;
      japi_standard_error(drmaa_errno, diag);
   }

   return drmaa_errno;
}

/**
 * @brief Return DRMAA version information
 *
 * Returns the major and minor version numbers of the DRMAA library.
 *
 * @param major Major number.
 * @param minor Minor number.
 * @param error_diagnosis Buffer for error diagnosis information.
 * @param error_diag_len Buffer length.
 *
 * @return DRMAA_ERRNO_INTERNAL_ERROR on error or DRMAA_ERRNO_SUCCESS
 *
 * @note MT-NOTE: drmaa_version() is MT safe
 */
int drmaa_version(unsigned int *major, unsigned int *minor,
                  char *error_diagnosis, size_t error_diag_len) {
   // nothing to diagnose, but the buffer is an empty string afterwards, as before
   const DrmaaBuffer diag_buffer(error_diagnosis, error_diag_len + 1);

   if (major != nullptr) {
      *major = 1;
   }

   if (minor != nullptr) {
      *minor = 0;
   }

   return DRMAA_ERRNO_SUCCESS;
}

/**
 * @brief Transform a DRMAA job path into SGE
 *
 * Transform a DRMAA job path into SGE qsub style -wd option. The following
 * substitutions are performed
 *    $drmaa_hd_ph$     --> $HOME
 *    $drmaa_incr_ph$   --> $TASK_ID
 * The $drmaa_incr_ph$ substitutions are performed only for bulk jobs
 * otherwise submission fails.
 *
 * An empty working directory is rejected, as qsub rejects an empty -wd: it
 * would reach qmaster as no working directory at all and the job would run
 * in the home directory (CS-3580).
 *
 * @param attrs the DRMAA job attribute list (drmaa_jt->strings)
 * @param args the list to which to append the switch
 * @param is_bulk 1 for bulk jobs 0 otherwise path
 * @param diag diagnosis information
 *
 * @return DRMAA error codes, DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE for an empty working directory
 *
 * @note MT-NOTE: drmaa_path2wd_opt() is MT safe
 */
static int drmaa_path2wd_opt(const ocs::tom::ConstList<ocs::tom::VA> attrs, ocs::tom::ListPtr<ocs::tom::SPA> &args,
                             const int is_bulk, std::string &diag) {
   DENTER(TOP_LAYER);

   std::optional<std::string> new_path;
   int drmaa_errno;

   if (const auto wd_attr = attrs.find_first<VA_variable>(DRMAA_WD)) {
      if (const char *value = wd_attr.get<VA_value>(); value == nullptr || *value == '\0') {
         ocs::uti::sprintf_assign(diag, "attribute " SFQ " must not be an empty string\n", DRMAA_WD);
         DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
      }
   }

   if ((drmaa_errno = drmaa_path2sge_path(attrs, is_bulk,
                                           DRMAA_WD, 0, new_path,
                                           diag)) == DRMAA_ERRNO_SUCCESS) {
      if (new_path) {
         const auto wd_attr = attrs.find_first<VA_variable>(DRMAA_WD);
         const char *value = wd_attr.get<VA_value>();

         DPRINTF("-wd = \"%s\"\n", new_path->c_str());

         const auto ep_opt = sge_add_arg(args, wd_OPT, MT_STRING, "-wd", value);
         ep_opt.set<SPA_argval_lStringT>(new_path->c_str());
      }
      else {
         drmaa_errno = DRMAA_ERRNO_SUCCESS;
      }
   }

   DRETURN(drmaa_errno);
}

/**
 * @brief Transform a DRMAA job path into SGE qsub style
 *
 * Transform a DRMAA job path into SGE qsub style path option. The following
 * substitutions are performed
 *    $drmaa_hd_ph$     --> $HOME
 *    $drmaa_wd_ph$     --> $CWD
 *    $drmaa_incr_ph$   --> $TASK_ID
 * The $drmaa_incr_ph$ substitutions are performed only for bulk jobs
 * otherwise submission fails.
 *
 * @param attrs the DRMAA job attribute list (drmaa_jt->strings)
 * @param args the list to which to append the switch
 * @param is_bulk 1 for bulk jobs 0 otherwise
 * @param attribute_key The DRMAA job template keyword for this path
 * @param sw The qsub switch to store this under
 * @param opt The type to store this under
 * @param diag diagnosis inforation
 * @param bFileStaging whether the file is staged; an input path is then mandatory
 *
 * @return DRMAA error codes
 *
 * @note MT-NOTE: drmaa_path2path_opt() is MT safe
 */
static int drmaa_path2path_opt(const ocs::tom::ConstList<ocs::tom::VA> attrs, ocs::tom::ListPtr<ocs::tom::SPA> &args,
                               const int is_bulk, const char *attribute_key, const char *sw,
                               const int opt, std::string &diag, const bool bFileStaging) {
   DENTER(TOP_LAYER);

   std::optional<std::string> new_path;
   int drmaa_errno;
   auto path_list = ocs::tom::ListPtr<ocs::tom::PN>::create("path_list");
   const char *unqualified_hostname = component_get_unqualified_hostname();

   if ((drmaa_errno = drmaa_path2sge_path(attrs, is_bulk,
                                           attribute_key, 1, new_path,
                                           diag)) == DRMAA_ERRNO_SUCCESS) {
      if (new_path) {
         const auto path_attr = attrs.find_first<VA_variable>(attribute_key);
         const char *value = path_attr.get<VA_value>();
         std::optional<std::string> cell;
         const char *path = nullptr;

         /* We must accept an empty path. This must be set to the default
          * path later.
          * A empty path means that the drmaa attribute is not set, so it
          * obviously doesn't  have to start with a colon.
          */
         if (const size_t colon = new_path->find(':'); new_path->empty()) {
            path = "";
         } else if (colon == 0) {  /* :path */
            path = new_path->c_str() + 1;
         } else if (colon != std::string::npos) { /* host:path */
            cell = new_path->substr(0, colon);
            path = new_path->c_str() + colon + 1;
         } else { /* path */
            /* DRMAA-Spec says: The path MUST begin with a colon! */
            ocs::uti::sprintf_assign(diag, MSG_DRMAA_PATH_NEEDS_COLON_S, attribute_key);
            DRETURN(DRMAA_ERRNO_INVALID_ARGUMENT);
         }

         const auto ep = path_list->push_back(ocs::tom::ElementPtr<ocs::tom::PN>::create());
         DPRINTF("PN_path = \"%s\"\n", path);
         if( strlen( path )>0 ) {
            ep.set<PN_path>(path);
         } else if( !strcmp( sw, "-i" ) && bFileStaging) {
            /* No default stdin_path for file staging! */
            ocs::uti::sprintf_assign(diag, MSG_DRMAA_NEEDS_INPUT_PATH);
            drmaa_errno = DRMAA_ERRNO_INVALID_ARGUMENT;
         }

         if (cell) {
            DPRINTF("PN_file_host = \"%s\"\n", cell->c_str());
            ep.set<PN_file_host>(ocs::tom::Host(cell->c_str()));
         } else {
            /* No host was given, so we use this host we are running on.*/
            ep.set<PN_file_host>(ocs::tom::Host(unqualified_hostname));
         }


         DPRINTF("FileStaging = %d\n", bFileStaging);
         ep.set<PN_file_staging>(bFileStaging);

         DPRINTF("Adding args\n");
         const auto ep_opt = sge_add_arg(args, opt, MT_LIST, sw, value);
         DPRINTF("Setting List\n");
         ep_opt.set<SPA_argval_lListT>(std::move(path_list));
      } else {
         drmaa_errno = DRMAA_ERRNO_SUCCESS;
      }
   }

   DRETURN(drmaa_errno);
}

/**
 * @brief Transform a DRMAA job path into SGE
 *
 * Transform a DRMAA job path into SGE counterpart. The following
 * substitutions are performed
 *    $drmaa_hd_ph$     --> $HOME
 *    $drmaa_wd_ph$     --> $CWD
 *    $drmaa_incr_ph$   --> $TASK_ID
 * The $drmaa_incr_ph$ substitutions are performed only for bulk jobs
 * otherwise submission fails.
 *
 * @param attrs the DRMAA job attribute list (drmaa_jt->strings)
 * @param is_bulk 1 for bulk jobs 0 otherwise
 * @param attribute_key The DRMAA job template keyword for this path
 * @param do_wd whether the WD placeholder should be used
 * @param[out] new_path The modified path; left as it is when the attribute is not set or on an error
 * @param diag diagnosis inforation
 *
 * @return DRMAA error codes
 *
 * @note MT-NOTE: drmaa_path2sge_path() is MT safe
 */
static int drmaa_path2sge_path(const ocs::tom::ConstList<ocs::tom::VA> attrs, const int is_bulk,
                               const char *attribute_key, const int do_wd,
                               std::optional<std::string> &new_path, std::string &diag) {
   DENTER(TOP_LAYER);

   if (const auto ep = attrs.find_first<VA_variable>(attribute_key)) {
      std::string ds;
      const char *p = nullptr;
      const char *value = ep.get<VA_value>();

      /* Only look for a hostname if the WD placeholder is being processed, i.e.
       * if we're processing a working directory path. */
      if (do_wd) {
         /* substitute DRMAA placeholder with Cluster Scheduler counterparts */
         p = strchr(value, ':');

         /* If there is a colon, skip past it */
         if (p != nullptr) {
            ds.push_back(':');
            value = p + 1;
         }
      }

      /* If there is no colon, we assume that the calling function will deal
       * with the problem since we can't know who's doing the calling and
       * whether there has to be a colon or not. */

      /* home directory and working directory placeholder only recognized at the
       * begin */
      if (strncmp(value, DRMAA_PLACEHOLDER_HD,
                  strlen(DRMAA_PLACEHOLDER_HD)) == 0) {
         ds.append("$HOME/");
         value += strlen(DRMAA_PLACEHOLDER_HD);
      }
      else if (strncmp(value, DRMAA_PLACEHOLDER_WD,
                       strlen(DRMAA_PLACEHOLDER_WD)) == 0) {
         if (do_wd) {
            ds.append("./");
            value += strlen(DRMAA_PLACEHOLDER_WD);
         }
         else {
            ocs::uti::sprintf_assign(diag, "working directory placeholder " SFQ " is not allowed "
                  "in the working directory path\n", DRMAA_PLACEHOLDER_WD);
            DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
         }
      }

      /* bulk job index placeholder recognized at any position */
      if ((p=strstr(value, DRMAA_PLACEHOLDER_INCR))) {

         if (!is_bulk) {
            /* reject incr placeholder for non-array jobs */
            ocs::uti::sprintf_assign(diag, "increment placeholder " SFQ " is only allowed in pathes "
                  "for bulk jobs\n", DRMAA_PLACEHOLDER_INCR);
            DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
         }

         if (p != value) {
            ds.append(value, p - value);
            value = p;
         }
         ds.append("$TASK_ID");
         value += strlen(DRMAA_PLACEHOLDER_INCR);
      }

      /* rest of the path */
      ds.append(value);
      new_path = std::move(ds);
   }

   DRETURN(DRMAA_ERRNO_SUCCESS);
}

/**
 * @brief Convert a DRMAA job template into the Grid
 *
 * All DRMAA job template attributes are translated into Cluster Scheduler
 * job attributes.
 *
 * @param drmaa_jt the DRMAA job template
 * @param is_bulk 1 for bulk jobs 0 otherwise
 * @param start start index for bulk jobs
 * @param end end index for bulk jobs
 * @param step increment for bulk jobs
 * @param diag diagnosis information
 *
 * @return the DRMAA error code and, on success, the Cluster Scheduler job (JB); the job is an empty
 *         handle on an error
 *
 * @note MT-NOTE: drmaa_job2sge_job() is MT safe except on FreeBSD, with
 *       restrictions imposed by sge_get_qtask_args().
 */
static std::tuple<int, ocs::tom::ElementPtr<ocs::tom::JB>>
drmaa_job2sge_job(const drmaa_job_template_t *drmaa_jt, const int is_bulk, const int start, const int end,
                  const int step, std::string &diag) {
   DENTER(TOP_LAYER);

   using Result = std::tuple<int, ocs::tom::ElementPtr<ocs::tom::JB>>;

   ocs::tom::ConstElement<ocs::tom::VA> ep;
   int drmaa_errno;
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_drmaa;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_native;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_default;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_job_cat;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_defaults;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_scriptfile;
   int read_scriptfile = 0;
   uint32_t jb_now = 0;

   uint32_t prog_number = component_get_component_id();
   uint32_t myuid = component_get_uid();
   const char *cell_root = bootstrap_get_cell_root();
   const char *username = component_get_username();
   const char *unqualified_hostname = component_get_unqualified_hostname();
   const char *qualified_hostname = component_get_qualified_hostname();

   /* make JB job description out of DRMAA job template */
   auto jt = ocs::tom::ElementPtr<ocs::tom::JB>::create();

   /* init range of jobids and put all tasks in 'active' state */
   if (job_set_submit_task_ids(*jt, start, end, step) ||
       job_initialize_id_lists(*jt, nullptr)) {
      japi_standard_error(DRMAA_ERRNO_NO_MEMORY, diag);
      DRETURN(Result(DRMAA_ERRNO_NO_MEMORY, nullptr));
   }

   jb_now = jt->get<JB_type>();

   /*
    * An error state does not exist with DRMAA jobs.
    * This setting is necessary to ensure e.g. jobs
    * with a wrong input path specification fail when
    * doing drmaa_wait(). An SGE job template attribute
    * could be supported to enable SGE error state.
    */
   JOB_TYPE_SET_NO_ERROR(jb_now);

   /* mark array job */
   if (is_bulk) {
      JOB_TYPE_SET_ARRAY(jb_now);
   }

   jt->set<JB_type>(jb_now);

   /*
    * read switches from the various defaults files
    */
   opt_list_append_opts_from_default_files(prog_number, cell_root, username, opts_defaults, &alp, environ);

   if (answer_list_has_error(&alp)) {
      ocs_drmaa_answer_list_to_diag(alp, diag);
      alp.reset();
      DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
   }
   alp.reset();

   /*
    * append the native spec switches to the list if they exist
    */
   if ((ep = drmaa_jt->strings->find_first<VA_variable>(DRMAA_NATIVE_SPECIFICATION))) {
      const char *value = ep.get<VA_value>();

      /* fix for IZ 2325: skip leading whitespace */
      while (isspace(*value)) {
         value++;
      }

      const int num_args = sge_quick_count_num_args(value);

      DPRINTF("processing %s, count %d = \"%s\"\n", DRMAA_NATIVE_SPECIFICATION, num_args, value);

      if (num_args != 0) {
         std::vector<std::string> args = sge_parse_args(value);
         std::vector<char *> argv = ocs_argv_from_strings(args);
         opt_list_append_opts_from_qsub_cmdline(prog_number, opts_native, &alp,
                                                const_cast<const char **>(argv.data()), environ);

         if (answer_list_has_error(&alp)) {
            ocs_drmaa_answer_list_to_diag(alp, diag);
            alp.reset();
            DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
         }
      }
   }

   alp.reset();

   if ((drmaa_errno = opt_list_append_opts_from_drmaa_attr(opts_drmaa,
                           *drmaa_jt->strings,
                           *drmaa_jt->string_vectors,
                           is_bulk, diag)) != DRMAA_ERRNO_SUCCESS) {
      DRETURN(Result(drmaa_errno, nullptr));
   }

   /*
    * Set up default options
    */
   opt_list_append_default_drmaa_opts(opts_default);

   /*
    * We will only read commandline options from scripfile if the script
    * itself should not be handled as binary.
    * There's a big danger in trying to parse the scriptfile that needs to be
    * documented.  The problem is that the path to the working directory and
    * hence to the script is relative to the execution host.  This code runs on
    * the submit host, so the working directory path may not point to the right
    * thing.  If it doesn't the only way we'll find out is the path to the
    * script doesn't exist.  If it just points to the wrong script, we have no
    * way of knowing it.
    */
   if (opt_list_is_X_true(*opts_native, "-b") ||
       (!opt_list_has_X(*opts_native, "-b") &&
        (opt_list_is_X_true(*opts_defaults, "-b") ||
        (!opt_list_has_X(*opts_defaults, "-b") &&
         opt_list_is_X_true(*opts_default, "-b"))))) {
      DPRINTF("Skipping options from script due to -b option\n");
   } else {
      std::optional<std::string> path;

      if (opt_list_has_X(*opts_drmaa, "-wd")) {
         const auto wd_opt = opts_drmaa->find_first<SPA_switch_val>("-wd");
         path = drmaa_expand_wd_path(username, wd_opt.get<SPA_argval_lStringT>(), &alp);

         if (!path) {
            ocs_drmaa_answer_list_to_diag(alp, diag);
            alp.reset();
            DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
         }
         alp.reset();
      }
      /* -cwd could also theoretically appear in opts_default, but since I
       * control what goes into opts_default, I know it isn't. */
      else if ((!(opt_list_has_X(*opts_native, "-cwd"))) &&
               (!(opt_list_has_X(*opts_defaults, "-cwd")))){
         path = drmaa_get_home_directory(username, &alp);
         alp.reset();
      }

      if (path) {
         DPRINTF("Using \"%s\" for the working directory.\n", path->c_str());
         opt_list_append_opts_from_script_path(prog_number, opts_scriptfile, path->c_str(), &alp,
                                                *opts_drmaa, environ);
      } else {
         DPRINTF("Using current directory for the working directory.\n");
         opt_list_append_opts_from_script(prog_number, opts_scriptfile, &alp, *opts_drmaa,
                                           environ);
      }

      if (answer_list_has_error(&alp)) {
         ocs_drmaa_answer_list_to_diag(alp, diag);
         alp.reset();
         DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
      }
      alp.reset();

      /* Note that we parsed the script file for command line options so that
       * we can reneg on it later if we need to. */
      read_scriptfile = 1;
   }

   /*
    * append the job category switches to the list if they exist
    */
   if (opt_list_has_X(*opts_drmaa, "-cat") ||
       opt_list_has_X(*opts_scriptfile, "-cat") ||
       opt_list_has_X(*opts_native, "-cat") ||
       opt_list_has_X(*opts_defaults, "-cat") ||
       opt_list_has_X(*opts_default, "-cat")) {
      // copy of the category: the option it comes from is erased
      std::string job_cat;
      ocs::tom::Element<ocs::tom::SPA> cat_opt;

      DPRINTF("Processing job category\n");

      /* This long series of ifs is really pointless since opts_drmaa is the
       * only one that can contain -cat.  However, I expect that at some point
       * -cat will be added as a normal switch to qsub et al, at which point
       * this long series of ifs becomes necessary. */
      if ((cat_opt = opts_drmaa->find_first<SPA_switch_val>("-cat")) != nullptr) {
         job_cat = cat_opt.get<SPA_argval_lStringT>();
         opts_drmaa->erase(cat_opt);
      } else if ((cat_opt = opts_scriptfile->find_first<SPA_switch_val>("-cat")) != nullptr) {
         job_cat = cat_opt.get<SPA_argval_lStringT>();
         opts_scriptfile->erase(cat_opt);
      } else if ((cat_opt = opts_native->find_first<SPA_switch_val>("-cat")) != nullptr) {
         job_cat = cat_opt.get<SPA_argval_lStringT>();
         opts_native->erase(cat_opt);
      } else if ((cat_opt = opts_defaults->find_first<SPA_switch_val>("-cat")) != nullptr) {
         job_cat = cat_opt.get<SPA_argval_lStringT>();
         opts_defaults->erase(cat_opt);
      } else if ((cat_opt = opts_default->find_first<SPA_switch_val>("-cat")) != nullptr) {
         job_cat = cat_opt.get<SPA_argval_lStringT>();
         opts_default->erase(cat_opt);
      } else {
         /* This theoretically can't happen. */
         diag = MSG_DRMAA_SWITCH_WITH_NO_CAT;
         DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
      }

      /* We need to document a standard practice for naming job categories, so
       * they don't conflict with command names.  I think something like
       * <cat_name>.cat would work fine. */
      std::vector<std::string> args = sge_get_qtask_args(job_cat.c_str(), &alp);

      if (answer_list_has_error(&alp)) {
         ocs_drmaa_answer_list_to_diag(alp, diag);
         alp.reset();
         DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
      }
      alp.reset();

      if (!args.empty()) {
         std::vector<char *> argv = ocs_argv_from_strings(args);
         opt_list_append_opts_from_qsub_cmdline(prog_number, opts_job_cat, &alp,
                                                const_cast<const char **>(argv.data()), environ);

         if (answer_list_has_error(&alp)) {
            ocs_drmaa_answer_list_to_diag(alp, diag);
            alp.reset();
            DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
         }
         alp.reset();

         /* Now, since the job category can affect whether the script files
          * get parsed for options, we have to step back a bit and make sure
          * that if the job category contained a -b option, that it's effect
          * gets counted appropriately. */
         if (opt_list_has_X(*opts_job_cat, "-b") &&
             !opt_list_has_X(*opts_native, "-b")) {
            /* We are only concerned with the native specification options
             * because those are the only ones that can override the job
             * category settings. */
            if (read_scriptfile && opt_list_is_X_true(*opts_job_cat, "-b")) {
               /* If we parsed the script file due to a -b n in the defaults files
                * or the DRMAA defaults or because of no -b option, and a -b y
                * is given in the job category, clear the script file options. */
               opts_scriptfile.reset();
            }
            else if (!read_scriptfile &&
                     !opt_list_is_X_true(*opts_job_cat, "-b")) {
               /* If we didn't parse the script file due to a -b y in the defaults
                * files or the DRMAA defaults, and a -b n is given in the job
                * category, parse the script file now. */
               /* No need to worry about recursion or infinite loops here since
                * the script file cannot contain -cat.  (-cat can only come from
                * DRMAA_JOB_CATEGORY.  If at some point in the future -cat gets
                * added as a normal switch to qsub et al, the issue of inifite
                * loops will have to be addressed.  The best solution at that
                * point will probably be to parse the job category before the
                * script file and simply not allow the script file to set the
                * job category.) */
               opt_list_append_opts_from_script(prog_number, opts_scriptfile, &alp,
                                                 *opts_drmaa, environ);

               if (answer_list_has_error(&alp)) {
                  ocs_drmaa_answer_list_to_diag(alp, diag);
                  alp.reset();
                  DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
               }
               alp.reset();
            }
         }
      } else {
         /* Bad job category */
         diag = MSG_DRMAA_UNKNOWN_JOB_CAT;
         DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
      }
   }

   /*
    * Merge all commandline options and interpret them.
    */
   auto opts_all = merge_drmaa_options(std::move(opts_default), std::move(opts_defaults),
                                       std::move(opts_scriptfile), std::move(opts_job_cat),
                                       std::move(opts_native), std::move(opts_drmaa));

   /* If the job is a bulk job, add the -t switch last so it takes top priority. */
   if (is_bulk) {
      if (drmaa_set_bulk_range(opts_all, start, end, step, &alp) != 0) {
         ocs_drmaa_answer_list_to_diag(alp, diag);
         alp.reset();
         DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
      }
      alp.reset();
   }

   uint32_t sync_option = SYNC_NO;
   alp = ocs_parse_job_parameter(myuid, username, cell_root, unqualified_hostname, qualified_hostname,
                                  *opts_all, jt, &sync_option);

   if (answer_list_has_error(&alp)) {
      ocs_drmaa_answer_list_to_diag(alp, diag);
      alp.reset();
      DRETURN(Result(DRMAA_ERRNO_DENIED_BY_DRM, nullptr));
   }
   alp.reset();
   job_set_command_line(*jt, "drmaa");

   DRETURN(Result(DRMAA_ERRNO_SUCCESS, std::move(jt)));
}

/**
 * @brief Convert the DRMAA attributes
 *
 * All DRMAA job template attributes are translated into qsub style option
 * ocs::tom::ElementData for parsing by ocs_parse_job_parameter()
 *
 * @param args list to which options will be appended
 * @param attrs list of DRMAA scalar attributes
 * @param vattrs list of DRMAA vector attributes
 * @param is_bulk 1 for bulk jobs 0 otherwise
 * @param diag diagnosis information
 *
 * @return DRMAA error codes
 *
 * @note MT-NOTE: opt_list_append_opts_from_drmaa_attr() is MT safe
 */
static int opt_list_append_opts_from_drmaa_attr(ocs::tom::ListPtr<ocs::tom::SPA> &args,
                                                const ocs::tom::ConstList<ocs::tom::VA> attrs,
                                                const ocs::tom::ConstList<ocs::tom::NSV> vattrs, const int is_bulk,
                                                std::string &diag) {
   DENTER(TOP_LAYER);

   int drmaa_errno;
   ocs::tom::ConstElement<ocs::tom::VA> ep;
   ocs::tom::ConstElement<ocs::tom::NSV> nsv;
   ocs::tom::Element<ocs::tom::SPA> ep_opt;
   const char *scriptname = nullptr;
   /* Turn each DRMAA attribute into a list entry. */

   DPRINTF("%d DRMAA attributes\n", static_cast<int>(attrs.size()));
   DPRINTF("%d DRMAA vector attributes\n", static_cast<int>(vattrs.size()));

   /* job name -- -N <name>*/
   if ((ep=attrs.find_first<VA_variable>(DRMAA_JOB_NAME))) {
      DPRINTF("processing %s = \"%s\"\n", DRMAA_JOB_NAME, ep.get<VA_value>());

      ep_opt = sge_add_arg(args, N_OPT, MT_STRING, "-N", ep.get<VA_value>());
      ep_opt.set<SPA_argval_lStringT>(ep.get<VA_value>());
   }

   /* job category -- -cat (not exposed in qsub) */
   if ((ep=attrs.find_first<VA_variable>(DRMAA_JOB_CATEGORY))) {
      const char *value = ep.get<VA_value>();

      DPRINTF("processing %s = \"%s\"\n", DRMAA_JOB_CATEGORY, value);

      DPRINTF("%d args before adding job cat\n", static_cast<int>(args->size()));
      ep_opt = sge_add_arg(args, cat_OPT, MT_STRING, "-cat", value);
      ep_opt.set<SPA_argval_lStringT>(value);
      DPRINTF("%d args after adding job cat\n", static_cast<int>(args->size()));
   }

   /* join files -- -j "y|n" */
   if ((ep=attrs.find_first<VA_variable>(DRMAA_JOIN_FILES))) {
      const char *value = ep.get<VA_value>();

      DPRINTF("processing %s = \"%s\"\n", DRMAA_JOIN_FILES, value);

      if (value[0] == 'y') {
         ep_opt = sge_add_arg(args, j_OPT, MT_INT32, "-j", "y");
         ep_opt.set<SPA_argval_lIntT>(true);
      }
      else {
         ep_opt = sge_add_arg(args, j_OPT, MT_INT32, "-j", "n");
         ep_opt.set<SPA_argval_lIntT>(false);
      }
   }

   /* working directory -- -wd (not exposed in qsub) */
   if ((drmaa_errno = drmaa_path2wd_opt(attrs, args, is_bulk, diag))
        != DRMAA_ERRNO_SUCCESS) {
      DRETURN(drmaa_errno);
   }

   /* jobs input/output/error stream -- -i/o/e */
   {
      const char* strvalue="";
      if( (ep=attrs.find_first<VA_variable>(DRMAA_TRANSFER_FILES ))) {
         strvalue = ep.get<VA_value>();
      }

      if((drmaa_errno = drmaa_path2path_opt(attrs, args, is_bulk,
               DRMAA_OUTPUT_PATH, "-o", o_OPT, diag, strchr( strvalue, 'o')?true:false))
         != DRMAA_ERRNO_SUCCESS) {
         DRETURN(drmaa_errno);
      }

      if((drmaa_errno = drmaa_path2path_opt(attrs, args, is_bulk,
               DRMAA_ERROR_PATH, "-e", e_OPT, diag, strchr( strvalue, 'e')?true:false))
         != DRMAA_ERRNO_SUCCESS) {
         DRETURN(drmaa_errno);
      }
      if((drmaa_errno = drmaa_path2path_opt(attrs, args, is_bulk,
               DRMAA_INPUT_PATH, "-i", i_OPT, diag, strchr( strvalue, 'i')?true:false))
         != DRMAA_ERRNO_SUCCESS) {
         DRETURN(drmaa_errno);
      }
   }

   /* user hold state -- -h */
   if ((ep=attrs.find_first<VA_variable>(DRMAA_JS_STATE))) {
      const char *value = ep.get<VA_value>();

      DPRINTF("processing %s = \"%s\"\n", DRMAA_JS_STATE, value);

      if (!strcmp(value, DRMAA_SUBMISSION_STATE_HOLD)) {
         ep_opt = sge_add_arg(args, h_OPT, MT_INT32, "-h", "");
         ep_opt.set<SPA_argval_lIntT>(MINUS_H_TGT_USER);
      }
   }

   /* job environment -- -v */
   if ((nsv = vattrs.find_first<NSV_name>(DRMAA_V_ENV))) {
      std::string env;
      // as before, nullptr goes to sge_add_arg() when nothing was ever appended
      bool env_written = false;
      std::string variable;
      ocs::tom::ConstList<ocs::tom::ST> olp = nsv.get<NSV_strings>();
      auto nlp = ocs::tom::ListPtr<ocs::tom::VA>::create("variable list");
      int first_time = 1;

      DPRINTF("processing %s\n", DRMAA_V_ENV);

      for (ocs::tom::ConstElement<ocs::tom::ST> oep : olp) {
         const char *str = oep.get<ST_name>();

         if (first_time) {
            first_time = 0;
         }
         else {
            env.push_back(',');
            env_written = true;
         }
         if (str != nullptr) {
            env.append(str);
            env_written = true;
         }

         ocs::uti::Tokenizer tok{str, "="};
         const auto variable_token = tok.next();
         if (!variable_token) {
            continue;
         }
         variable.assign(*variable_token);

         // a variable given twice keeps the last value (CS-3053)
         auto nep = nlp->find_first<VA_variable>(variable.c_str());
         if (nep == nullptr) {
            nep = nlp->emplace_back<VA_variable>(variable.c_str());
         }

         // the value is the rest of the entry, it may contain '=' itself: no delimiter
         const std::optional<std::string> value = tok.next_string("");
         nep.set<VA_value>(value ? value->c_str() : nullptr);
      }

      DPRINTF("\"%s\"\n", env.c_str());

      ep_opt = sge_add_arg(args, v_OPT, MT_LIST, "-v", env_written ? env.c_str() : nullptr);
      ep_opt.set<SPA_argval_lListT>(std::move(nlp));
   }

   /* email address -- -M */
   if ((nsv = vattrs.find_first<NSV_name>(DRMAA_V_EMAIL))) {
      std::string email;
      // as before, nullptr goes to sge_add_arg() when nothing was ever appended
      bool email_written = false;
      ocs::tom::ConstList<ocs::tom::ST> olp = nsv.get<NSV_strings>();
      auto nlp = ocs::tom::ListPtr<ocs::tom::MR>::create("mail list");
      int first_time = 1;

      DPRINTF("processing %s = ", DRMAA_V_EMAIL);

      for (ocs::tom::ConstElement<ocs::tom::ST> oep : olp) {
         const char *str = oep.get<ST_name>();

         if (first_time) {
            first_time = 0;
         }
         else {
            email.push_back(',');
            email_written = true;
         }
         if (str != nullptr) {
            email.append(str);
            email_written = true;
         }

         // CS-3188: parsed and merged like qsub -M - an address is kept once, every entry of a user is compared,
         // the mail domain without regard to case. An entry qsub -M refuses, such as an empty one, is refused
         // here as well instead of being dropped silently
         auto [mail_ret, mail_list] = mailrec_parse(str);
         if (mail_ret != 0) {
            ocs::uti::sprintf_assign(diag, MSG_PARSE_WRONGMAILLISTFORMATXSPECTOMOPTION_S, str != nullptr ? str : "");
            DRETURN(DRMAA_ERRNO_INVALID_ATTRIBUTE_VALUE);
         }
         ocs_mailrec_merge(nlp, std::move(mail_list));
      }


      DPRINTF("\"%s\"\n", email.c_str());

      ep_opt = sge_add_arg(args, M_OPT, MT_LIST, "-M", email_written ? email.c_str() : nullptr);
      ep_opt.set<SPA_argval_lListT>(std::move(nlp));
   }

   /* email supression -- -m */
   if ((ep=attrs.find_first<VA_variable>(DRMAA_BLOCK_EMAIL))) {
      const char *value = ep.get<VA_value>();

      DPRINTF("processing %s = \"%s\"\n", DRMAA_BLOCK_EMAIL, value);

      if (value[0] == '1') {
         ep_opt = sge_add_arg(args, m_OPT, MT_INT32, "-m", "n");
         ep_opt.set<SPA_argval_lIntT>(NO_MAIL);
      }
      else if (value[0] == '0') {
         /* This needs to be implemented so that DRMAA can reenable email that
          * may have been blocked by a job cat, native spec, et al.  Since we
          * don't have the granularity to say how exactly to unblock the email,
          * we just assume an innocuous default, i.e. email when the job is
          * done.  This should definitely be documented somewhere. */
         ep_opt = sge_add_arg(args, m_OPT, MT_INT32, "-m", "e");
         ep_opt.set<SPA_argval_lIntT>(MAIL_AT_EXIT);
      }
      else {
         DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
      }
   }

   /* job start time -- -a */
   if ((ep=attrs.find_first<VA_variable>(DRMAA_START_TIME))) {
      uint32_t timeval;
      const std::optional<std::string> value = drmaa_time2sge_time(ep.get<VA_value>(), diag);

      if (!value) {
         /* diag is set by drmma_time2sge_time */
         DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
      }

      DPRINTF("processing %s = \"%s\"\n", DRMAA_START_TIME, value->c_str());

      if (!ulong_parse_date_time_from_string(&timeval, nullptr, value->c_str())) {
         diag = MSG_DRMAA_INVALID_TIME_STRING;
         DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
      }

      ep_opt = sge_add_arg(args, a_OPT, MT_UINT32, "-a", value->c_str());
      ep_opt.set<SPA_argval_lUlong64T>(sge_gmt32_to_gmt64(timeval));
   }

   /* remote command -- last thing on the command line before the job args */
   if (!(ep=attrs.find_first<VA_variable>(DRMAA_REMOTE_COMMAND))) {
      DPRINTF("no remote command given\n");

      diag = "job template must have \"" DRMAA_REMOTE_COMMAND "\" attribute set";

      DRETURN(DRMAA_ERRNO_DENIED_BY_DRM);
   }

   if ((scriptname = ep.get<VA_value>()) != nullptr) {
      DPRINTF("remote command is \"%s\"\n", scriptname);
      ep_opt = sge_add_arg(args, 0, MT_STRING, STR_PSEUDO_SCRIPT, nullptr);
      ep_opt.set<SPA_argval_lStringT>(scriptname);

      /* job arguments -- last thing on the command line */
      if ((nsv = vattrs.find_first<NSV_name>(DRMAA_V_ARGV))) {
         ocs::tom::ConstList<ocs::tom::ST> lp = nsv.get<NSV_strings>();

         DPRINTF("processing %s\n", DRMAA_V_ARGV);

         for (ocs::tom::ConstElement<ocs::tom::ST> aep : lp) {
            DPRINTF("arg: \"%s\"\n", aep.get<ST_name>());
            ep_opt = sge_add_arg(args, 0, MT_STRING, STR_PSEUDO_JOBARG, nullptr);
            ep_opt.set<SPA_argval_lStringT>(aep.get<ST_name>());
         }
      }
   }

   DPRINTF("%d args at end of method\n", static_cast<int>(args->size()));

   DRETURN(DRMAA_ERRNO_SUCCESS);
}

/**
 * @brief Append the DRMAA default setting
 *
 * All DRMAA default settings are translated into qsub style option
 * ocs::tom::ElementData for parsing by ocs_parse_job_parameter()
 *
 * @param opts list to which options will be appended, created when it is an empty handle
 *
 * @note MT-NOTE: opt_list_append_default_drmaa_opts() is MT safe
 */
static void opt_list_append_default_drmaa_opts(ocs::tom::ListPtr<ocs::tom::SPA> &opts) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::SPA> ep_opt;
   /* average priority of 0 -- -p 0 */
   DPRINTF("setting default priority to 0\n");
   ep_opt = sge_add_arg(opts, p_OPT, MT_INT32, "-p", "0");
   ep_opt.set<SPA_argval_lIntT>(0);

   /* We always use binary submission mode by default. A native spec, job
    * category, or default file attribute can use -b n to reenable script
    * attributes.
    */
   DPRINTF("enabling binary mode\n");
   ep_opt = sge_add_arg(opts, b_OPT, MT_INT32, "-b", "y");
   ep_opt.set<SPA_argval_lIntT>(1);

   /* Bugfix: Issuezilla #658
    * In order to work around Bug #476, I set DRMAA to not spawn an exec
    * shell. */
   DPRINTF("disabling execution shell\n");
   ep_opt = sge_add_arg(opts, shell_OPT, MT_INT32, "-shell", "n");

   /* Bugfix: Issuezilla #1151
    * Not only should -w e be allowed, it should be set by default.  The main
    * reason for this is to make the API friendlier.  Without -w e set by
    * default, jobs which will never be scheduled can be submitted without
    * a problem, but the API is not rich enough to allow the application to
    * discover post-facto that the jobs will never run.  With -w e jobs that
    * will never be scheduled cannot be submitted, a fact that the application
    * will note immediately without further need of explanation.  The main
    * argument against setting -w e by default is performance overhead.  In the
    * end we decided for setting -w e by default because developer experience
    * is very important, and if the performance overhead becomes too great, the
    * option can always be turned off in the native specification or job
    * category. */
   DPRINTF("disabling submission of unschedulable jobs\n");
   ep_opt = sge_add_arg(opts, w_OPT, MT_INT32, "-w", "e");
   ep_opt.set<SPA_argval_lIntT>(ERROR_VERIFY);

   DRETURN_VOID;
}

/**
 * @brief Merge the various option lists into a single list
 *
 * All options from the six lists are combined into one list, lowest
 * precedence first. Each list but the DRMAA one has prune_arg_list() called
 * on it to remove inappropriate options.
 *
 * @param opts_default_in list with default options, consumed
 * @param opts_defaults_in list with options from default files, consumed
 * @param opts_scriptfile_in list with options from the script file, consumed
 * @param opts_job_cat_in list with options from the job category, consumed
 * @param opts_native_in list with options from the native spec, consumed
 * @param opts_drmaa_in list with options from the DRMAA attributes, consumed
 *
 * @return the merged list, an empty handle if all six lists were empty handles
 *
 * @note MT-NOTE: merge_drmaa_options() is MT safe
 */
static ocs::tom::ListPtr<ocs::tom::SPA>
merge_drmaa_options(ocs::tom::ListPtr<ocs::tom::SPA> &&opts_default_in,
                    ocs::tom::ListPtr<ocs::tom::SPA> &&opts_defaults_in,
                    ocs::tom::ListPtr<ocs::tom::SPA> &&opts_scriptfile_in,
                    ocs::tom::ListPtr<ocs::tom::SPA> &&opts_job_cat_in,
                    ocs::tom::ListPtr<ocs::tom::SPA> &&opts_native_in,
                    ocs::tom::ListPtr<ocs::tom::SPA> &&opts_drmaa_in) {
   DENTER(TOP_LAYER);

   // the lists handed over are consumed on every path
   auto opts_default = std::move(opts_default_in);
   auto opts_defaults = std::move(opts_defaults_in);
   auto opts_scriptfile = std::move(opts_scriptfile_in);
   auto opts_job_cat = std::move(opts_job_cat_in);
   auto opts_native = std::move(opts_native_in);
   auto opts_drmaa = std::move(opts_drmaa_in);
   ocs::tom::ListPtr<ocs::tom::SPA> opts_all;

   /*
    * Order is very important here — lowest precedence source first,
    * highest last. For the -q switch each higher-precedence source
    * REPLACES the -q from every lower source (mirroring qsub's
    * opt_list_merge_command_lines in source/clients/common/ocs_client_parse.cc).
    * Without this, a native spec like -q myqueue@myhost gets unioned with
    * the sge_request default instead of overriding it — regression fixed by
    * CS-2404. Every other switch is simply concatenated; the "last value
    * per variable wins" behaviour for -l et al. is handled later in
    * ocs_parse_job_parameter.
    */
   if (opts_default) {
      DPRINTF("Adding default options\n");
      prune_arg_list(*opts_default);

      if (!opts_all) {
         opts_all = std::move(opts_default);
      } else {
         opts_all->splice(std::move(opts_default));
      }
   }

   if (opts_defaults) {
      DPRINTF("Adding defaults options\n");
      prune_arg_list(*opts_defaults);

      if (!opts_all) {
         opts_all = std::move(opts_defaults);
      } else {
         opts_all->splice(std::move(opts_defaults));
      }
   }

   // the queue requests (-q) of each later source override those of the earlier ones
   if (opts_scriptfile) {
      DPRINTF("Adding scriptfile options\n");
      prune_arg_list(*opts_scriptfile);

      if (!opts_all) {
         opts_all = std::move(opts_scriptfile);
      } else {
         ocs_opt_list_override_queues(*opts_all, std::move(opts_scriptfile));
      }
   }

   if (opts_job_cat) {
      DPRINTF("Adding job cat options\n");
      prune_arg_list(*opts_job_cat);

      if (!opts_all) {
         opts_all = std::move(opts_job_cat);
      } else {
         ocs_opt_list_override_queues(*opts_all, std::move(opts_job_cat));
      }
   }

   if (opts_native) {
      DPRINTF("Adding native options\n");
      prune_arg_list(*opts_native);

      if (!opts_all) {
         opts_all = std::move(opts_native);
      } else {
         ocs_opt_list_override_queues(*opts_all, std::move(opts_native));
      }
   }

   if (opts_drmaa) {
      DPRINTF("Adding drmaa options\n");
      /* No need to prune since options are already bounded by DRMAA */
      if (!opts_all) {
         opts_all = std::move(opts_drmaa);
      } else {
         ocs_opt_list_override_queues(*opts_all, std::move(opts_drmaa));
      }
   }

   DRETURN(opts_all);
}

/**
 * @brief Remove inappropriate options
 *
 * All options from the list which are not appropriate for DRMAA are removed
 *
 * @param args list to prune
 *
 * @note MT-NOTE: prune_arg_list() is MT safe
 */
static void prune_arg_list(const ocs::tom::List<ocs::tom::SPA> args) {
   DENTER(TOP_LAYER);

   /*  o=override, +=keep, -=remove
o   -a date_time                           request a job start time
+   -ac context_list                       add context variable(s)
+   -A account_string                      use account at host
+   -b y|n                                 handle command as binary
+   -c ckpt_selector                       define type of checkpointing for job
+   -ckpt ckpt-name                        request checkpoint method
+   -clear                                 skip previous definitions for job
-?  -cwd                                   use current working directory
+   -C directive_prefix                    define command prefix for job script
+   -dc simple_context_list                remove context variable(s)
+   -dl date_time                          request a deadline initiation time
o   -e path_list                           specify standard error stream path(s)
o   -h                                     place user hold on job
+   -hard                                  consider following requests "hard"
-   -help                                  print this help
+   -hold_jid job_identifier_list          define jobnet interdependencies
+   -hold_jid_ad job_identifier_list       define jobnet array interdependencies
o   -i file_list                           specify standard input stream file(s)
+   -j y|n                                 merge stdout and stderr stream of job
+   -l resource_list                       request the given resources
+   -m mail_options                        define mail notification events
+   -masterq destin_id_list                bind master task to queue(s)
o   -M mail_list                           notify these e-mail addresses
+   -notify                                notify job before killing/suspending it
+   -now y[es]|n[o]                        start job immediately or not at all
o   -N name                                specify job name
o   -o path_list                           specify standard output stream path(s)
+   -p priority                            define job's relative priority
+   -pe pe-name slot_range                 request slot range for parallel jobs
+   -P project_name                        set job's project
+   -q destin_id_list                      bind job to queue(s)
+   -r y|n                                 define job as (not) restartable
+   -sc context_list                       set job context (replaces old context)
+   -soft                                  consider following requests as soft
-   -sync                                  wait for job to complete
+   -S path_list                           command interpreter to be used
-   -t task_id_range                       create a job-array with these tasks
o   -v variable_list                       export these environment variables
-   -verify                                do not submit just verify
o   -V                                     export all environment variables
+   -w e|n                                 verify mode (error|none) for jobs
-   -w w|v                                 verify mode (warning|just verify) for jobs
+   -@ file                                read commandline input from file
   */
   ocs::tom::Element<ocs::tom::SPA> element;

   /* skip arguments that aren't supported */
   while ((element = args.find_first<SPA_switch_val>("-help"))) {
      args.erase(element);
   }

   /* This one isn't supported because bulk jobs are handled through the
    * drmaa_run_bulk_jobs() method. */
   while ((element = args.find_first<SPA_switch_val>("-t"))) {
      args.erase(element);
   }

   while ((element = args.find_first<SPA_switch_val>("-verify"))) {
      args.erase(element);
   }

   // @todo "-w w|v" is listed above as removed, but it never was: the former loop here asked for the next "-w"
   //       with an iterator no lookup had started, which finds nothing, so it never ran (as lGetElemStrNextRW()
   //       before it); it is left out instead of starting to remove the switch now

   if (sge_getenv(ENABLE_CWD_ENV) == nullptr) {
      while ((element = args.find_first<SPA_switch_val>("-cwd"))) {
         args.erase(element);
      }
   }

   while ((element = args.find_first<SPA_switch_val>("-sync"))) {
      args.erase(element);
   }

   DRETURN_VOID;
}

/**
 * @brief Read a field of one or two decimal digits of a DRMAA time string
 *
 * Replaces the `%2d` of sscanf() (CS-3423). The field is read as a prefix, as before: the caller goes on after
 * it. Different from `%2d`, a sign or whitespace in front of the digits is not taken.
 *
 * @param text where the field starts
 * @param[out] value receives the number, is left as it is if there is no digit
 * @return the character after the field, nullptr if @p text does not start with a digit
 */
static const char *drmaa_parse_two_digits(const char *text, int &value) {
   if (!isdigit(static_cast<unsigned char>(text[0]))) {
      return nullptr;
   }
   const size_t length = isdigit(static_cast<unsigned char>(text[1])) ? 2 : 1;
   return ocs::uti::parse_number(std::string_view{text, length}, value) ? text + length : nullptr;
}

/**
 * @brief Read a field of exactly @p width decimal digits of a DRMAA time string
 *
 * Replaces atoi() on a copy of the field (CS-3438), which took "1a" as 1 and "ab" as 0. A sign or whitespace
 * is no digit.
 *
 * @param text where the field starts
 * @param width the number of digits
 * @param[out] value receives the number, is left as it is if the field is not @p width digits
 * @return true if the field is @p width digits
 */
static bool drmaa_parse_fixed_digits(const char *text, const size_t width, int &value) {
   for (size_t i = 0; i < width; i++) {
      // stops at the terminator, which is no digit
      if (!isdigit(static_cast<unsigned char>(text[i]))) {
         return false;
      }
   }
   return ocs::uti::parse_number(std::string_view{text, width}, value);
}

/**
 * @brief Read `hh:mm` of a DRMAA time string, after optional whitespace
 *
 * @param text where the field starts
 * @param[out] first receives the hours
 * @param[out] second receives the minutes
 * @return the character after the minutes, nullptr if @p text does not hold `hh:mm`
 */
static const char *drmaa_parse_hh_mm(const char *text, int &first, int &second) {
   while (isspace(static_cast<unsigned char>(*text))) {
      text++;
   }
   text = drmaa_parse_two_digits(text, first);
   if (text == nullptr || *text != ':') {
      return nullptr;
   }
   return drmaa_parse_two_digits(text + 1, second);
}

/**
 * @brief Convert DRMAA time strings to SGE time strings
 *
 * The DRMAA time string is converted into an SGE time string.  If the
 * resulting time string represents a time in the past, and any of the date
 * elements were not specified in the DRMAA time string, the least order
 * date element will be incremented.
 *
 * The hour, minute and time zone fields are read with drmaa_parse_hh_mm() since CS-3423, as prefix fields like
 * before; the year, month, day and second fields with drmaa_parse_fixed_digits() since CS-3438: each must be
 * exactly its digits, a month or day that is not two digits is an error now.
 *
 * @param drmaa_time the DRMAA time string
 * @param diag errors
 *
 * @return The time as a string, std::nullopt on a parse error (diag holds the reason)
 *
 * @note MT-NOTE: drmaa_time2sge_time() is MT safe
 */
static std::optional<std::string> drmaa_time2sge_time(const char *drmaa_time, std::string &diag) {
   DENTER(TOP_LAYER);

   /* SGE time format is [[CC]]YY]MMDDhhmm.[ss] */
   /* DRMAA time format is [[[[CC]YY/]MM/]DD] hh:mm[:ss] [{-|+}UU:uu] */
   int year, month, day, hour, minute, second, tz_hours, tz_minutes;
   int century_set = 0, year_set = 0, month_set = 0, day_set = 0;
   int tz_diff_hours, tz_diff_minutes;
   const char *p1, *p2;
   char tz_sign[2], sge_time[68]; /* We will always build a string 15 + 1 long (yet printf used below does *not* truncate numbers! */
   time_t now;
   struct tm gmnow;
   struct tm herenow;

   /* Get default times */
   time(&now);
   gmtime_r(&now, &gmnow);
   localtime_r(&now, &herenow);

   /* Set parsed times to defaults */
   year = -1;
   month = -1;
   day = -1;
   hour = -1;
   minute = -1;
   second = -1;
   tz_sign[0] = '\0';
   tz_hours = -1;
   tz_minutes = -1;
   const std::string start{drmaa_time};
   p1 = start.c_str();
   p2 = strchr(p1, '/');

   /* Look for year */
   if (p2 != nullptr) {
      /* If we found a /, we know we have either a month or year */
      if ((p2 - p1)/sizeof(char) == 4) {
         /* 4 digit year given */
         if (!drmaa_parse_fixed_digits(p1, 4, year)) {
            diag = MSG_DRMAA_TIME_PARSE_ERROR;
            DRETURN(std::nullopt);
         }
         century_set = 1;
         year_set = 1;
         p1 = p2 + 1;
      }
      else if ((p2 - p1)/sizeof(char) == 2) {
         /* 2 digit year or month given.  We'll sort it out later. */
         if (!drmaa_parse_fixed_digits(p1, 2, year)) {
            diag = MSG_DRMAA_TIME_PARSE_ERROR;
            DRETURN(std::nullopt);
         }
         year_set = 1;
         p1 = p2 + 1;
      }
      else {
         /* Whatever comes before the slash can only be 2 or 4 characters */
         diag = MSG_DRMAA_TIME_PARSE_ERROR;
         DRETURN(std::nullopt);
      }
   }
   else {
      /* No year or month given.  Set the year now and worry about the month
       * later. */
      /* tm_year is number of years since 1900.  Since we add 2000 later, we
       * have to subtract 100 now. */
      year = gmnow.tm_year - 100;
   }

   p2 = strchr(p1, '/');

   /* If we found a second slash, that means the year, month, and day were
    * specified. */
   if (p2 != nullptr) {
      /* 2 digit month given.  Set the month now and worry about the day later. */
      if (p2 - p1 != 2 || !drmaa_parse_fixed_digits(p1, 2, month)) {
         diag = MSG_DRMAA_TIME_PARSE_ERROR;
         DRETURN(std::nullopt);
      }
      month_set = 1;
      p1 = p2 + 1;
   }
   else {
      if (year_set) {
         /* If there's only on slash, what we thought was a year was really a
          * month. */
         month = year;
         /* tm_year is number of years since 1900.  Since we add 2000 later, we
          * have to subtract 100 now. */
         year = gmnow.tm_year - 100;
         month_set = 1;
         year_set = 0;
      }
      else {
         /* No month given */
         month = gmnow.tm_mon + 1;
      }
   }

   p2 = strchr(p1, ' ');

   /* If we find a space that's 2 characters from the last slash, we've found
    * the day. */
   if ((p2 != nullptr) && ((p2 - p1)/sizeof(char) == 2)) {
      /* 2 digit day given. */
      if (!drmaa_parse_fixed_digits(p1, 2, day)) {
         diag = MSG_DRMAA_TIME_PARSE_ERROR;
         DRETURN(std::nullopt);
      }
      day_set = 1;
      p1 = p2 + 1;
   }
   else {
      /* No day given */
      day = gmnow.tm_mday;
   }

   /* Hour and minute are required; leading whitespace is skipped. */
   if (drmaa_parse_hh_mm(p1, hour, minute) == nullptr) {
      /* Hour and minute as hh:mm is required in DRMAA date strings. */
      diag = MSG_DRMAA_TIME_PARSE_ERROR;
      DRETURN(std::nullopt);
   }

   /* Rather than trying to figure out how much whitespace was skipped
    * before getting to the hour and minute, we just find the colon between the
    * hour and minute and add 2 to get past the minutes. */
   p2 = strchr(p1, ':');
   p1 = p2 + 1;
   p2 += 3;

   /* If the character after the minutes is a :, we've found the seconds. */
   if (*p2 == ':') {
      /* 2 digit seconds given */
      if (!drmaa_parse_fixed_digits(p2 + 1, 2, second)) {
         diag = MSG_DRMAA_TIME_PARSE_ERROR;
         DRETURN(std::nullopt);
      }
      /* Set our pointer to the end of the minutes plus 1 for the colon plus 2
       * for the seconds. */
      p1 = p2 + 3;
   }
   else {
      /* No seconds given */
      second = 0;
      /* Set our pointer to the end of the minutes. */
      p1 = p2;
   }

   /* Check that if a day and month were given that they are a valid
    * combination.  Also check that the hour, minute, and second are ok.  We're
    * making the assumption here that gmtime() isn't going to return out of
    * range values.  We deal with the case of setting a day and getting a month
    * from gmtime that don't work together later. */
   if ((day_set && (day > 31)) ||
       (month_set && (day > 30) &&
        ((month == 4) || (month == 6) || (month == 9) || (month == 11))) ||
       (month_set && (day > 29) &&
        ((month == 2) && (year % 4 == 0))) ||
       (month_set && (day > 28) && (month == 2)) ||
       (month_set && (month > 12)) ||
       (hour > 23) || (minute > 59) || (second > 59)) {
      diag.append(MSG_DRMAA_TIME_PARSE_ERROR);
      DRETURN(std::nullopt);
   }
   /* If the day was gotten from gmtime(), check if the resulting date is in the
    * past.  If it is, increment the day and ripple the change through the
    * month and year. */
   else if (!day_set) {
      if ((hour < gmnow.tm_hour) ||
          ((hour == gmnow.tm_hour) &&
           ((minute < gmnow.tm_min) ||
            ((minute == gmnow.tm_min) && (second < gmnow.tm_sec))))) {
         day++;

         if ((day > 31) ||
             ((day > 30) &&
              ((month == 4) || (month == 6) || (month == 9) || (month == 11))) ||
             ((day > 29) &&
              ((month == 2) && (year % 4 == 0))) ||
             ((day > 28) && (month == 2))) {
            day = 1;
            month++;

            if (month > 12) {
               month = 1;
               year++;
            }
         }
      }
   }
   /* If the month was gotten from gmtime(), check if the resulting date is in
    * the past.  If it is, increment the month and ripple the change though the
    * year. */
   else if (!month_set) {
      /* Make sure that the date is not in the past.  It doesn't matter if the
       * day of the month doesn't exist in the current month.  From the
       * perspective of determining what's earlier, it will work fine. */
      if ((day < gmnow.tm_mday) ||
               ((day == gmnow.tm_mday) &&
               ((hour < gmnow.tm_hour) ||
                 ((hour == gmnow.tm_hour) &&
                  ((minute < gmnow.tm_min) ||
                   ((minute == gmnow.tm_min) && (second < gmnow.tm_sec))))))) {
         month++;

         if (month > 12) {
            month = 1;
            year++;
         }
      }

      /* Now make sure that the month and day make sense together. */
      if ((day > 30) && ((month == 4) || (month == 6) || (month == 9) || (month == 11))) {
         day -= 30;
         month++;
      }
      else if ((day > 29) && ((month == 2) && (year % 4 == 0))) {
         day -= 29;
         month++;
      }
      else if ((day > 28) && (month == 2)) {
         day -= 28;
         month++;
      }
   }
   /* If the year was gotten from gmtime(), check if the resulting date is in
    * the past.  If it is, increment the year.  The change will automatically
    * ripple through the century. */
   else if (!year_set) {
      if ((month < gmnow.tm_mon + 1) ||
          ((month == gmnow.tm_mon + 1) &&
           ((day < gmnow.tm_mday) ||
            ((day == gmnow.tm_mday) &&
             ((hour < gmnow.tm_hour) ||
              ((hour == gmnow.tm_hour) &&
               ((minute < gmnow.tm_min) ||
                ((minute == gmnow.tm_min) && (second < gmnow.tm_sec))))))))) {
      /* Here we can just increment the year because even if it grows larger
       * than 99, since the century is added to it, it all works out. */
         year++;
      }
   }

   /* If the year was set as two digits, or if the year was gotten from gmtime(),
    * Add the current century to it. */
   if (!century_set) {
      year += 2000;
   }

   /* It's ok to deal with the timezone after doing all the math to validate the
    * date because timezone only affects hours and minutes, and we never
    * increment or get defaults for hours or minutes; they're required to be
    * specified. */
   tz_diff_hours = herenow.tm_hour - gmnow.tm_hour;
   tz_diff_minutes = herenow.tm_min - gmnow.tm_min;

   /* The tz info may follow after whitespace and is either all present or all
    * not present: a sign (any character, checked below) and hh:mm. */
   while (isspace(static_cast<unsigned char>(*p1))) {
      p1++;
   }
   if (*p1 != '\0' && drmaa_parse_hh_mm(p1 + 1, tz_hours, tz_minutes) != nullptr) {
      tz_sign[0] = *p1;
      tz_sign[1] = '\0';
      /* If we read all three fields, check the sign and adjust the hour and
       * minute accordingly. */
      if (tz_sign[0] == '+') {
         hour += tz_diff_hours - tz_hours;
         minute += tz_diff_minutes - tz_minutes;
      }
      else if (tz_sign[0] == '-') {
         hour += tz_diff_hours + tz_hours;
         minute += tz_diff_minutes + tz_minutes;
      }
      else {
         /* The sign must always be present and be a + or - */
         diag = MSG_DRMAA_TIME_PARSE_ERROR;
         DRETURN(std::nullopt);
      }
   }
   /* If no timezone info was given, just use whatever hour and minute were in
    * the DRMAA date string. */

   /* Build the SGE date string from the parsed components. sprintf adds the
    * terminating character for us. */
   snprintf(sge_time, sizeof(sge_time), "%.4d%.2d%.2d%.2d%.2d.%.2d", year, month, day, hour, minute, second);

   DRETURN(std::string(sge_time));
}

/**
 * @brief Convert DRMAA_WD to a usable path
 *
 * The DRMAA_WD is translated into a usable path by converting $drmaa_hd_ph$
 * into the user's home directory path.  Note that $drmaa_inc_ph$ is not
 * translated.  This function is used only when parsing the script file.
 * because $drmaa_inc_ph$ only has a value after the job has been submitted,
 * it is not useful for finding the script, and hence is not allowed in
 * conjunction with "-b n".
 *
 * @param username the user's name
 * @param path the DRMAA_WD string
 * @param answer_list errors
 *
 * @return The expanded path, std::nullopt on an error (answer_list holds the reason)
 *
 * @note MT-NOTE: drmaa_expand_wd_path() is MT safe except on FreeBSD
 */
static std::optional<std::string> drmaa_expand_wd_path(const char *username, const char *path,
                                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   std::string file;

   DPRINTF("Expanding \"%s\"\n", path);

   /* First look for the job index placeholder.  It is illegal. */
   if (strstr(path, "$TASK_ID") != nullptr) {
         answer_list_add(answer_list, MSG_DRMAA_INC_NOT_ALLOWED, STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR);
         DRETURN(std::nullopt);
   }

   /* If the home directory placeholder is found at the beginning of the
    * path, replace it with the user's home directory on the current
    * machine in hopes that it's the same home directory as on the exec
    * host. */
   if (!strncmp(path, "$HOME", 5)) {
      const std::optional<std::string> homedir = drmaa_get_home_directory(username, answer_list);

      if (!homedir) {
         DRETURN(std::nullopt);
      }

      file = *homedir + (path + 5);
   }
   else {
      file = path;
   }

   DPRINTF("Expanded to \"%s\"\n", file.c_str());
   DRETURN(file);
}

/**
 * @brief Get the user's home directory
 *
 * Returns the user's home directory as determined from nsswitch.conf.
 *
 * @param username the user's name
 * @param answer_list errors
 *
 * @return the home directory path, std::nullopt on an error (answer_list holds the reason)
 *
 * @note MT-NOTE: drmaa_get_home_directory() is MT safe except on FreeBSD
 */
static std::optional<std::string> drmaa_get_home_directory(const char *username,
                                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   struct passwd pw_struct;
   std::vector<char> buffer(get_pw_buffer_size());
   const struct passwd *pwd = sge_getpwnam_r(username, &pw_struct, buffer.data(), buffer.size());

   if (!pwd) {
      answer_list_add_sprintf(answer_list, STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR, MSG_USER_INVALIDNAMEX_S,
                              username);
      DRETURN(std::nullopt);
   }

   if (!pwd->pw_dir) {
      answer_list_add_sprintf(answer_list, STATUS_EDISK, ANSWER_QUALITY_ERROR, MSG_USER_NOHOMEDIRFORUSERX_S,
                              username);
      DRETURN(std::nullopt);
   }

   DRETURN(std::string(pwd->pw_dir));
}

/**
 * @brief Set the bulk job switch for the given range
 *
 * Adds a "-t range" option to the opts list for the given task id range.
 *
 * @param opts the list to which the -t option will be added
 * @param start the beginning of the task id range
 * @param end the end of the task id range
 * @param step the increment between consequetive task ids
 * @param alp errors
 *
 * @return 0 on success, 1 on an error
 *
 * @note MT-NOTE: drmaa_set_bulk_range() is MT safe
 */
static int drmaa_set_bulk_range(ocs::tom::ListPtr<ocs::tom::SPA> &opts, const int start, const int end,
                                const int step, ocs::tom::ListPtr<ocs::tom::AN> *alp) {
   DENTER(TOP_LAYER);

   std::string str;
   ocs::uti::sprintf_assign(str, "%d-%d:%d", start, end, step);

   ocs::tom::ListPtr<ocs::tom::RN> task_id_range_list;
   range_list_parse_from_string(task_id_range_list, alp, str.c_str(), false, true, INF_NOT_ALLOWED);

   if (task_id_range_list) {
      const auto ep_opt = sge_add_arg(opts, t_OPT, MT_STRING, "-t", str.c_str());
      ep_opt.set<SPA_argval_lListT>(std::move(task_id_range_list));

      DRETURN(0);
   }
   else {
      DRETURN(1);
   }
}

static drmaa_attr_names_t *drmaa_fill_supported_vector_attributes(std::string &diag) {
   return drmaa_fill_string_vector(drmaa_supported_vector);
}

/**
 * @brief The names of the supported scalar attributes, as a string vector
 *
 * The fixed names of #drmaa_supported_nonvector and, when delegated file
 * staging is enabled, DRMAA_TRANSFER_FILES.
 *
 * @param diag error info
 * @return the string vector, nullptr if it cannot be allocated
 */
static drmaa_attr_names_t *drmaa_fill_supported_nonvector_attributes(std::string &diag) {
   DENTER(TOP_LAYER);

   drmaa_attr_names_t *p = nullptr;

   p = drmaa_fill_string_vector(drmaa_supported_nonvector);

   if (p != nullptr && japi_is_delegated_file_staging_enabled(diag)) {
      DPRINTF("adding \"%s\"\n", DRMAA_TRANSFER_FILES);
      try {
         ocs_drmaa_string_vector_append(p, DRMAA_TRANSFER_FILES);
      } catch (const ocs::RuntimeException &) {
         // no memory: no exception crosses the C API of libdrmaa
         japi_delete_string_vector(reinterpret_cast<drmaa_attr_values_t *>(p));
         p = nullptr;
      }
   }

   DRETURN(p);
}
