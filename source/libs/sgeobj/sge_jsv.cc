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
 *   Copyright: 2008 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/                                   

/** @file
 * @brief Job submission verifiers: the instances and their life cycle
 *
 * A JSV is an external script that inspects and may modify every job as it is
 * submitted. It runs either in the submit client or in qmaster.
 *
 * @see sge_jsv.h
 */

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/poll.h>
#include <optional>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_FaultPoint.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_unistd.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_jsv_script.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JSV.h"

/*
 * defines the timeout between the soft shutdown signal and the kill
 */
/// Seconds to wait for a JSV script to exit before killing it
#define JSV_QUIT_TIMEOUT (5)

/*
 * This mutex is used to secure the jsv_list below.
 */
static pthread_mutex_t jsv_mutex = PTHREAD_MUTEX_INITIALIZER;

/*
 * Each element in this list contains data which shows the state
 * of the corresponding JSV. The order of the elements in the list 
 * is important because the JSV's are executed in that order.
 */
static ocs::tom::ListData *jsv_list = nullptr;   /* JSV; process lifetime, read through checked handles */

/*
 * Time the calling thread spent taking the global lock back at the end of its
 * last jsv_do_verify() for a server JSV (CS-3368, CS-3422), read by jsv_last_relock_ns().
 */
static thread_local uint64_t jsv_relock_ns = 0;

/*
 * Time the calling thread spent updating its JSV list in its last jsv_do_verify(),
 * including stopping replaced processes (CS-3422), read by jsv_last_update_ns().
 */
static thread_local uint64_t jsv_update_ns = 0;

/**
 * @brief Read the monotonic clock
 *
 * @return its value in ns, 0 if it cannot be read
 */
static uint64_t
jsv_monotonic_ns() {
   timespec ts{};
   if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
      return 0;
   }
   return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

/**
 * @brief The time the calling thread spent taking the global lock back in its last jsv_do_verify()
 *
 * jsv_do_verify() gives the global write lock up while it updates, starts, talks
 * to and stops a server JSV and takes it back at its end (CS-3422). The wait for it is part of the time of
 * jsv_do_verify(); the caller uses this value to book it apart (CS-3368).
 *
 * @return the time in ns, 0 if jsv_do_verify() did not give the lock up
 *
 * @note MT-NOTE: jsv_last_relock_ns() is MT safe, the value is thread-local
 */
uint64_t
jsv_last_relock_ns() {
   return jsv_relock_ns;
}

/**
 * @brief The time the calling thread spent updating its JSV list in its last jsv_do_verify()
 *
 * Updating the list stops the processes of a JSV whose configuration or script changed, and a process that
 * does not end on QUIT is waited for up to JSV_QUIT_TIMEOUT. Before CS-3422 qmaster did this in
 * jsv_is_enabled(), with the global lock held; now jsv_do_verify() does it without the lock. It is not part of
 * the runtime of the JSV for the job, which the caller compares with the threshold of jsv_params.
 *
 * @return the time in ns
 *
 * @note MT-NOTE: jsv_last_update_ns() is MT safe, the value is thread-local
 */
uint64_t
jsv_last_update_ns() {
   return jsv_update_ns;
}

/**
 * @brief Creates a new JSV object and initializes its attributes
 *
 * Returns a new JSV instance.
 *
 * @param name Name od the new JSV element
 * @param context JSV_CONTEXT_CLIENT or thread name
 * @param answer_list AN list
 * @param jsv_url JSV URL
 * @param type type part of 'jsv_url'
 * @param user user part of 'jsv_url'
 * @param scriptfile path part of 'jsv_url'
 *
 * @return the new JSV, now first in the list of JSVs, or an empty handle if 'scriptfile' does not exist
 *
 * @note MT-NOTE: jsv_create() is MT safe
 */
static ocs::tom::Element<ocs::tom::JSV>
jsv_create(const char *name, const char *context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *jsv_url,
           const char *type, const char *user, const char *scriptfile) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::JSV> ret;

   if (name != nullptr && scriptfile != nullptr) {
      SGE_STRUCT_STAT st{};

      if (SGE_STAT(scriptfile, &st) == 0) {
         auto new_jsv = ocs::tom::ElementPtr<ocs::tom::JSV>::create();
         char pid_buffer[256];

         snprintf(pid_buffer, sizeof(pid_buffer), pid_t_fmt, (pid_t)-1);
         new_jsv->set<JSV_name>(name);
         new_jsv->set<JSV_context>(context);
         new_jsv->set<JSV_url>(jsv_url);
         new_jsv->set<JSV_type>(type);
         new_jsv->set<JSV_user>(user);
         new_jsv->set<JSV_command>(scriptfile);
         new_jsv->set<JSV_pid>(pid_buffer);
         new_jsv->set<JSV_send_env>(false);
         new_jsv->set<JSV_in>(nullptr);
         new_jsv->set<JSV_out>(nullptr);
         new_jsv->set<JSV_err>(nullptr);
         new_jsv->set<JSV_has_to_restart>(false);
         new_jsv->set<JSV_last_mod>(st.st_mtime);
         new_jsv->set<JSV_test>(false);

         ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);

         if (jsv_list == nullptr) {
            // the list lives as long as the process, so it stays a raw static
            jsv_list = ocs::tom::ListPtr<ocs::tom::JSV>::create("").release();
         }
         ret = ocs::tom::List<ocs::tom::JSV>(jsv_list).push_front(std::move(new_jsv));

         jsv_lock.unlock();
      } else {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_JSV_EXISTS_S, scriptfile);
      }
   }
   DRETURN(ret);
}

/**
 * @brief The process id of a JSV script
 *
 * The id is parsed strictly (CS-3423); the text is the one jsv_set_pid() wrote, anything else counts as not running.
 *
 * @param jsv the JSV
 * @return the process id, or -1 if the script is not running
 */
static pid_t
jsv_get_pid(const ocs::tom::ConstElement<ocs::tom::JSV> jsv) {
   DENTER(TOP_LAYER);

   pid_t pid = -1;
   const char *pid_string = nullptr;

   pid_string = jsv.get<JSV_pid>();
   if (pid_string != nullptr && !ocs::uti::parse_number(pid_string, pid)) {
      pid = -1;
   }
   DRETURN(pid);
}

/**
 * @brief Store the process id of a JSV script
 *
 * @param jsv the JSV
 * @param pid the process id, -1 if the script is not running
 */
static void
jsv_set_pid(const ocs::tom::Element<ocs::tom::JSV> jsv, const pid_t pid) {
   DENTER(TOP_LAYER);

   char pid_buffer[256]; /* it is sure that pid is smaller than 256 characters */

   snprintf(pid_buffer, sizeof(pid_buffer), pid_t_fmt, pid);
   jsv.set<JSV_pid>(pid_buffer);
   DRETURN_VOID;
}

/**
 * @brief Whether the script of a JSV is running
 *
 * @param jsv the JSV
 * @return true if the script was started and not stopped since
 */
static bool
jsv_is_started(const ocs::tom::ConstElement<ocs::tom::JSV> jsv) {
   DENTER(TOP_LAYER);
   DRETURN((jsv_get_pid(jsv) != -1) ? true : false);
}

/**
 * @brief Whether the stdin pipe of a JSV script takes data, waiting at most 5 seconds
 *
 * @param jsv the JSV, started
 * @param answer_list not used
 * @return true if data can be sent
 */
static bool
jsv_is_send_ready(const ocs::tom::ConstElement<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   bool ret = false;
   const int timeout = 5;
   int fd;
   int lret;

   fd = fileno((FILE *) jsv.get<JSV_in>());

   {
      struct pollfd pfds;
      memset(&pfds, 0, sizeof(struct pollfd));
      pfds.fd = fd;
      pfds.events |= POLLOUT;
      lret = poll(&pfds, 1, timeout * 1000);
      if (lret != -1 && lret != 0) {
         if (pfds.revents & POLLOUT) {
            ret = true;
         }
      }
   }

   if (ret) {
      DPRINTF("JSV - fd is ready. Data can be sent\n");
   } else {
      DPRINTF("JSV - fd is NOT ready\n");
   }
   DRETURN(ret);
}

/**
 * @brief Write data to the stdin pipe of a JSV script
 *
 * @param jsv the JSV, started
 * @param answer_list receives an error message
 * @param buffer the data, a null terminated string
 * @param size the length of 'buffer'
 * @return true if all data was written
 */
static bool
jsv_send_data(const ocs::tom::ConstElement<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
              const char *buffer, const size_t size) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (jsv_is_send_ready(jsv, answer_list)) {
      int lret;

      lret = fprintf((FILE *)jsv.get<JSV_in>(), "%s", buffer);
      fflush((FILE *)jsv.get<JSV_in>());
      if ((size_t)lret != size) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_JSV_SEND_S);
         ret = false;
      }
   } else {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_JSV_SEND_READY_S);
      ret = false;
   } 
   DRETURN(ret);
}

/**
 * @brief Start a JSV isntance
 *
 * A call to this function starts a new JSV instance if it is
 * currently not running. Handles to pipe ends will be stored
 * internally so that it is possible to communicate with the
 * process which was started by this function.
 *
 * @param jsv JSV data structure
 * @param answer_list AN list where error messages are stored.
 *
 * @return error state true  - success false - error
 *
 * @note MT-NOTE: jsv_start() is not MT safe
 */
bool jsv_start(const ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (jsv != nullptr && !jsv_is_started(jsv)) {
      const char *scriptfile = jsv.get<JSV_command>();
      const char *user = jsv.get<JSV_user>();
      pid_t pid = -1;
      FILE *fp_in = nullptr;
      FILE *fp_out = nullptr;
      FILE *fp_err = nullptr;
      SGE_STRUCT_STAT st;

      if (SGE_STAT(scriptfile, &st) == 0) {
         /* set the last modification time of the script */
         jsv.set<JSV_last_mod>(st.st_mtime);

         pid = sge_peopen_r("/bin/sh", 0, scriptfile, 
                            (user != nullptr ? user : get_admin_user_name()), nullptr,
                            &fp_in, &fp_out, &fp_err, false);
         if (pid == -2) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_JSV_STARTPERMISSION);
            ret = false;
         } else if (pid <= 0) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_JSV_START_S, scriptfile);
            ret = false;
         } else {
            jsv_set_pid(jsv, pid);
            jsv.set<JSV_in>(fp_in);
            jsv.set<JSV_out>(fp_out);
            jsv.set<JSV_err>(fp_err);
            // CS-3308: an incomplete line of a former process must not be joined with the new one
            jsv.set<JSV_out_pending>("");
            jsv.set<JSV_err_pending>("");

            /* we need it non blocking */
            fcntl(fileno(fp_out), F_SETFL, O_NONBLOCK);
            fcntl(fileno(fp_err), F_SETFL, O_NONBLOCK);

            INFO(MSG_JSV_STARTED_S, scriptfile);
         }
      } else {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_JSV_EXISTS_S, scriptfile);
         ret = false;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Stop a JSV instance which was previously started
 *
 * Stop a running JSV instance which was previously started. If the
 * variable 'try_soft_quit' is set to 'true' then this function tries
 * to communicate with the process. It will then send a "QUIT" string
 * to pipe end which is connected with the stdin of the JSV process.
 * If the script does then not terminate within JSV_QUIT_TIMEOUT
 * seconds then it will be terminated hard via kill signal.
 *
 * @param jsv JSV element
 * @param answer_list AN element
 * @param try_soft_quit "true" if the JSV should terminate itself
 *
 * @return error state true  - success false - error
 *
 * @note MT-NOTE: jsv_stop() is MT safe
 *
 * @see #jsv_start
 */
bool
jsv_stop(const ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
         const bool try_soft_quit) {
   DENTER(TOP_LAYER);

   bool ret = true;
   pid_t pid = -1;

   /* stop is only possible if it was started before */
   pid = jsv_get_pid(jsv);
   if (pid != -1) {
      const char *scriptfile = jsv.get<JSV_command>();
      struct timeval t;

      /* 
       * send a quit command to stop the JSV softly.
       * give it then JSV_QUIT_TIMEOUT seconds before
       * the kill is triggered (sge_peclose)
       */
      if (try_soft_quit) {
         jsv_send_command(jsv, answer_list, "QUIT");
         t.tv_sec = JSV_QUIT_TIMEOUT;
      } else {
         t.tv_sec = 0;
      }
  
      /*
       * kill the JSV process
       */ 
      sge_peclose(pid, (FILE *)jsv.get<JSV_in>(), 
                  (FILE *)jsv.get<JSV_out>(), (FILE *)jsv.get<JSV_err>(), &t);

      jsv.set<JSV_in>(nullptr);
      jsv.set<JSV_out>(nullptr);
      jsv.set<JSV_err>(nullptr);
      // CS-3308: an incomplete line of a former process must not be joined with the new one
      jsv.set<JSV_out_pending>("");
      jsv.set<JSV_err_pending>("");

      INFO(MSG_JSV_STOPPED_S, scriptfile);

      jsv_set_pid(jsv, -1);
   }   
   DRETURN(ret);
}

/**
 * @brief Strip trailing spaces and tabs
 *
 * What sge_dstring_strip_trailing_blanks() did to each part of a JSV URL.
 *
 * @param[in,out] text the text to strip
 * @return nothing
 */
static void
jsv_strip_trailing_blanks(std::string &text) {
   while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
      text.pop_back();
   }
}

/**
 * @brief Parses a JSV URL
 *
 * This function parses the given 'jsv_url' and fills 'type', 'user' and 'path' with the parsed elements.
 * A type or a user that is not specified with the JSV URL leaves the corresponding variable unchanged.
 * A JSV URL has following format:
 *    jsi_url := client_jsv_url | server_jsv_url ;
 *    server_jsi_url := [ type ":" ] [ user "@" ] path ;
 *    client_jsi_url := [ type ":" ] path ;
 * The type ends at the first ':', the user at the first '@' after it; a separator at the very start of its part
 * gives no type or no user. A ':' or '@' behind the first '/' is part of the absolute path, not a separator.
 * Trailing blanks of each part are stripped silently.
 * Within client JSVs it is not allowed to specify a user. This function
 * has to be used with value 'true' for the parameter 'in_client'.
 * If an error happens during parsing then this function will fill
 * 'answer_list' with a corresponding message and the function will
 * return with value 'false' otherwise 'true' will be returned.
 *
 * @param jsv_url the JSV URL; nullptr parses nothing and succeeds
 * @param answer_list answer_list
 * @param[out] type receives the type, e.g. "script", if the URL names one
 * @param[out] user receives the user name, if the URL names one
 * @param[out] path receives the absolute path to a script or binary, replacing its content
 * @param in_client true in commandline clients false within qmaster
 *
 * @return error state true  - success false - error
 *
 * @note MT-NOTE: ocs_jsv_url_parse() is MT safe
 */
bool ocs_jsv_url_parse(const char *jsv_url, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                       std::optional<std::string> &type, std::optional<std::string> &user, std::string &path,
                       const bool in_client) {
   DENTER(TOP_LAYER);

   bool success = true;

   if (jsv_url != nullptr) {
      /*
       * string till the first ':' is the type. then the user name follows
       * till the '@' character and after that we have the path name.
       * strip also white space at the and of each token silently.
       * CS-3536: the path is absolute, so a separator is one only in front of the first '/'.
       * A ':' or '@' inside the path belongs to the path.
       */
      const std::string_view url{jsv_url};
      std::string_view rest = url;
      if (const size_t colon = url.find(':'); colon != std::string_view::npos && colon < url.find('/')) {
         if (colon > 0) {
            type.emplace(url.substr(0, colon));
         }
         rest = url.substr(colon + 1);
      }
      std::string_view path_part = rest;
      if (const size_t at = rest.find('@'); at != std::string_view::npos && at < rest.find('/')) {
         if (at > 0) {
            user.emplace(rest.substr(0, at));
         }
         path_part = rest.substr(at + 1);
      }
      path.assign(path_part);

      if (type) {
         jsv_strip_trailing_blanks(*type);
      }
      if (user) {
         jsv_strip_trailing_blanks(*user);
      }
      jsv_strip_trailing_blanks(path);

      const char *t = type ? type->c_str() : nullptr;
      const char *u = user ? user->c_str() : nullptr;
      // the path is always there, possibly empty, as it was with the sge_dstring buffer
      const char *p = path.c_str();

      DPRINTF("type = %s\n", t != nullptr? t : "<null>");
      DPRINTF("u = %s\n", u != nullptr ? u : "<null>");
      DPRINTF("p = %s\n", p);

      /*
       * either the type is not specified (the type "script" is used)
       * or "script" has to be specified. In future we might support 
       * "sharedlib" or others 
       */
      if (t == nullptr || strcmp(t, "script") == 0) {
         if (in_client && u != nullptr) {
            // CS-3536: a client JSV runs as the submit user, a user in its URL is an error
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, 
                                    ANSWER_QUALITY_ERROR, MSG_JSV_USER_S);
            success = false;
         } else {
            if ((sge_is_file(p) && sge_is_executable(p)) || strcasecmp(NONE_STR, p) == 0) {
               if (u != nullptr) {
                  struct passwd pw_struct;
                  const int size = get_pw_buffer_size();
                  // only the result pointer is checked, the strings in the buffer are not used
                  std::vector<char> buffer(size);
                  const struct passwd *pw = sge_getpwnam_r(u, &pw_struct, buffer.data(), size);
                  if (pw == nullptr) {
                     answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,  
                                              MSG_JSV_USER_EXIST_S, u);
                     success = false;
                  }
               } else {
                  /* we have only type and a path this is ok because user is optional */
                  success = true;
               }
            } else {
               answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                       MSG_JSV_FILE_EXEC_S, p);
               success = false;
            }
         }
      } else {
         answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR, 
                                 MSG_JSV_URL_TYPE_S, t);
         success = false;
      }
   }
   DRETURN(success);
}

/**
 * @brief Sends a command to a JSV script
 *
 * Sends the 'message' to the 'jsv' script. If this fails then
 * 'answer_list' will be filled.
 *
 * @param jsv JSV element
 * @param answer_list answer list
 * @param message null terminated string
 *
 * @return error state true  - success false - failed
 *
 * @note MT-NOTE: jsv_send_command() is MT safe
 */
bool jsv_send_command(const ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                      const char *message) {
   DENTER(TOP_LAYER);

   bool ret = true;

   // CS-3301: a protocol line ends at the first line break. A value of the job containing one
   // would let the submitting user add protocol lines of his choice (PARAM USER, BEGIN, ...),
   // so such a line is never sent; the caller rejects the job.
   if (strpbrk(message, "\n\r") != nullptr) {
      std::string shown{message, strcspn(message, "\n\r")};
      answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_LINEBREAK_S, shown.c_str());
      DRETURN(false);
   }

   std::string new_message{message};
   new_message.push_back('\n');
   DPRINTF("JSV(%s) >> %s\n", jsv.get<JSV_context>(), message);
   ret = jsv_send_data(jsv, answer_list, new_message.c_str(), new_message.size());
   DRETURN(ret);
}

/**
 * @brief Adds a new JSV
 *
 * By calling this function a new JSV element will be registered internally.
 * The JSV will be initialized with the values 'name", 'context', and
 * 'jsv_url'. The 'name' and 'context' will be used to identify the JSV.
 * In command line clients the 'context' string JSV_CONTEXT_CLIENT should
 * be passed to this function. Within qmaster the name of the thread
 * which calls this function sould be used as 'context' string.
 * The JSV data structures will be initialized but the JSV is not started
 * when this function returns.
 * In case of any errors the 'answer_list' will be filled and the function
 * will return with the value 'false' instead of 'true'.
 *
 * @param name JSV name (used for error messages)
 * @param context JSV context name (to identify this JSV)
 * @param answer_list AN answer list
 * @param jsv_url JSV URL
 *
 * @return error state true  - success false - false
 *
 * @note MT-NOTE: jsv_list_add() is MT safe
 */
bool jsv_list_add(const char *name, const char *context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                  const char *jsv_url) {
   DENTER(TOP_LAYER);

   bool ret = true;
   if (strcasecmp(NONE_STR, jsv_url) != 0) {
      std::optional<std::string> type;
      std::optional<std::string> user;
      std::string path;
      const bool in_client = strcmp(context, JSV_CONTEXT_CLIENT) == 0;

      // CS-3318: a JSV is created only from a URL that could be parsed
      if (!ocs_jsv_url_parse(jsv_url, answer_list, type, user, path, in_client)) {
         ret = false;
      } else {
         // a part the URL does not name is nullptr, as the untouched sge_dstring buffer gave it
         const auto new_jsv = jsv_create(name, context, answer_list, jsv_url, type ? type->c_str() : nullptr,
                                         user ? user->c_str() : nullptr, path.c_str());
         if (!new_jsv) {
            ret = false;
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Remove a JSV script
 *
 * Remove all JSV scripts were 'name' and 'context' matches.
 *
 * @param name name of a JSV script
 * @param context JSV_CLIENT_CONTEXT or thread name
 *
 * @return error status true  - success false - error
 *
 * @note MT-NOTE: jsv_list_remove() is MT safe
 */
bool jsv_list_remove(const char *name, const char *context) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (name != nullptr && context != nullptr) {
      ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);
      const ocs::tom::List<ocs::tom::JSV> list(jsv_list);
      const auto jsvs = list.find_all<JSV_context>(context);
      for (auto jsv_next = jsvs.begin(); jsv_next != jsvs.end();) {
         const auto jsv = *jsv_next;
         // the next element is looked up before the current one is erased
         ++jsv_next;

         if ((strcmp(jsv.get<JSV_name>(), name) == 0) &&
             (strcmp(jsv.get<JSV_context>(), context) == 0)) {
            list.erase(jsv);
         }
      }
      jsv_lock.unlock();
   }
   DRETURN(ret);
}

/**
 * @brief Is JSV enabled in the given context
 *
 * Returns if a job has to go through jsv_do_verify(): a JSV is configured, or the context still has a JSV
 * element whose process jsv_do_verify() has to stop because the configuration changed to none.
 *
 * CS-3422: the function does not start or stop a JSV process any more. qmaster calls it with the global lock
 * held, and stopping a process waits up to JSV_QUIT_TIMEOUT for it; jsv_do_verify() updates the JSV list
 * without the global lock.
 *
 * @param context the context to ask about, e.g. #JSV_CONTEXT_CLIENT
 *
 * @return is jsv active true  - there are active JSVs false - JSV is not configured
 *
 * @note MT-NOTE: jsv_is_enabled() is MT safe
 */
bool 
jsv_is_enabled(const char *context) {
   DENTER(TOP_LAYER);

   // the configuration has a lock of its own (LOCK_MASTER_CONF), the global lock is not needed for it
   const std::optional<std::string> jsv_url = mconf_get_jsv_url();
   const char *url = ocs_conf_c_str(jsv_url);
   bool ret = url != nullptr && strcasecmp(url, NONE_STR) != 0;

   ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);
   // reached by every job submission; in qmaster the caller holds LOCK_GLOBAL for writing as well
   OCS_FAULT_POINT("jsv_enabled");
   if (!ret && context != nullptr) {
      const auto jsvs = ocs::tom::List<ocs::tom::JSV>(jsv_list).find_all<JSV_context>(context);
      ret = jsvs.begin() != jsvs.end();
   }
   jsv_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief Remove all JSV elements
 *
 * Remove all JSV elements from the global 'jsv_list'
 *
 * @return error state true  - success false - failed
 *
 * @note MT-NOTE: jsv_list_remove_all() is MT safe
 */
bool jsv_list_remove_all() {
   DENTER(TOP_LAYER);

   bool ret = true;

   ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);
   const ocs::tom::List<ocs::tom::JSV> list(jsv_list);
   auto jsv_next = list.front();
   while (jsv_next) {
      const auto jsv = jsv_next;
      jsv_next = jsv.next();
      jsv_stop(jsv, nullptr, true);
      list.erase(jsv);
   }
   jsv_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief Update configuration and state of a JSV
 *
 * A call to this function either updates the configuration and/or
 * state of a existing JSV or it creates a new one. 'name' and
 * 'context' are used to identify if the JSV already exists. If
 * it does not exist then it will be created.
 * If the JSV exists then it is tested if the provided 'jsv_url'
 * is different from the jsv_url stored in the JSV element. In
 * that case the provided 'jsv_url' will be used as new
 * configuration value. If the JSV process is already running
 * then it will be stopped. The process will also be stopped
 * if the script file which was used to create the JSV process
 * has been changed.
 *
 * @param name name of the JSV element
 * @param context context string which indentifies JSVs
 * @param answer_list AN answer list
 * @param jsv_url JSV URL string
 *
 * CS-3422: the processes are stopped after jsv_mutex is released. Stopping one waits up to JSV_QUIT_TIMEOUT
 * for it, and qmaster threads that hold the global lock take jsv_mutex as well (jsv_is_enabled()). The
 * elements of a context belong to the thread of that context, no other thread changes or removes them
 * in the meantime; an element of a JSV that is switched off is removed after its process was stopped.
 *
 * CS-3535: every JSV of the context whose URL changes gets type, user and command of the new URL. A new
 * URL that cannot be parsed leaves the JSVs unchanged, the answer list holds the reason and false is
 * returned; the JSVs of the context are then not looked at further.
 *
 * @return error state true  - success false - error
 *
 * @note MT-NOTE: jsv_list_update() is not MT safe
 */
bool jsv_list_update(const char *name, const char *context,
                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *jsv_url) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (name != nullptr && context != nullptr) {
      bool already_exists = false;

      /*
       * Update the information stored in a JSV element. If the URL did
       * not change then it is not necessary do anything. But if something changed
       * then update the information and set a flag (JSV_has_to_restart)
       * that indicates that a JSV process which might be already running, is 
       * restarted before the next job verification is done. If the setting
       * is changed to none then stop the process and remove data structures.
       */
      // CS-3422: the JSVs to stop, and of them the ones to remove afterwards
      std::vector<ocs::tom::Element<ocs::tom::JSV>> to_stop;
      std::vector<ocs::tom::Element<ocs::tom::JSV>> to_remove;
      {
         // CS-3535: the URL is the same for every JSV of the context, it is parsed once for all of them
         bool not_parsed = true;
         std::optional<std::string> type;
         std::optional<std::string> user;
         std::string path;
         bool use_old_url = (jsv_url == nullptr) ? true : false;

         ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);

         ret = true;
         const ocs::tom::List<ocs::tom::JSV> list(jsv_list);
         const auto jsvs = list.find_all<JSV_context>(context);
         for (auto jsv_next = jsvs.begin(); ret && jsv_next != jsvs.end();) {
            const auto jsv = *jsv_next;
            const char *old_jsv_url = nullptr;

            /* position pointer to the next element */
            ++jsv_next;

            old_jsv_url = jsv.get<JSV_url>();
            if (use_old_url) {
               jsv_url = old_jsv_url;
            }

            /* 
             * stop the process if the configuration changed or if the file was modified 
             */
            if (strcmp(old_jsv_url, jsv_url) != 0) {
               DTRACE;

               /* 
                * did we get a JSV URL or "none" as new setting? 
                * depending on that either change the jsv settings and trigger a restart
                * or trigger termination of jsv process and remove the jsv element
                */
               if (strcasecmp(jsv_url, NONE_STR) != 0) {
                  if (not_parsed) {
                     const bool in_client = strcmp(context, JSV_CONTEXT_CLIENT) == 0;
                     not_parsed = false;
                     /*
                      * CS-3535: a URL that cannot be parsed changes no JSV, the answer list holds the reason.
                      * The URL is the same for all JSVs of the context and this is the first one that
                      * needs it, so no JSV was changed before.
                      */
                     if (!ocs_jsv_url_parse(jsv_url, answer_list, type, user, path, in_client)) {
                        ret = false;
                        break;
                     }
                  }

                  // a part the URL does not name is nullptr
                  jsv.set<JSV_type>(type ? type->c_str() : nullptr);
                  jsv.set<JSV_user>(user ? user->c_str() : nullptr);
                  jsv.set<JSV_command>(path.c_str());
                  jsv.set<JSV_url>(jsv_url);
                  INFO(MSG_JSV_SETTING_S, context);
                  to_stop.push_back(jsv);
               } else {
                  to_stop.push_back(jsv);
                  to_remove.push_back(jsv);
                  INFO(MSG_JSV_STOP_S, context);
               }
            } else {
               SGE_STRUCT_STAT st;

               DTRACE;
   
               if (SGE_STAT(jsv.get<JSV_command>(), &st) == 0 && 
                   jsv.get<JSV_last_mod>() != (uint32_t)st.st_mtime) {
                  INFO(MSG_JSV_TIME_S, context);
                  to_stop.push_back(jsv);
               }
            }

            DTRACE;

            /*
             * independent if the jsv was modified or deleted - don't create it below
             */
            already_exists = true;
         }

         jsv_lock.unlock();
      }

      for (const auto jsv : to_stop) {
         jsv_stop(jsv, answer_list, true);
      }
      if (!to_remove.empty()) {
         ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);
         ocs::tom::List<ocs::tom::JSV> list(jsv_list);
         for (const auto jsv : to_remove) {
            list.erase(jsv);
         }
      }

      /*
       * create a new JSV element if no one exists
       */
      if (ret && !already_exists && jsv_url != nullptr && strcasecmp(jsv_url, NONE_STR) != 0) {
         ret = jsv_list_add(name, context, answer_list, jsv_url);
      }
   }
   DRETURN(ret);
}

/**
 * @brief Describe the JSVs of a context, for the module tests (CS-3535)
 *
 * Each JSV of 'context' gives one string "<type> <user> <command>", a part that is not set is "-".
 *
 * @param context the context of the JSVs
 * @return one description per JSV, in list order
 *
 * @note MT-NOTE: ocs_jsv_list_describe() is MT safe
 */
std::vector<std::string> ocs_jsv_list_describe(const char *context) {
   std::vector<std::string> result;
   const auto part = [](const char *value) { return value != nullptr ? value : "-"; };

   ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);
   for (const auto jsv : ocs::tom::List<ocs::tom::JSV>(jsv_list).find_all<JSV_context>(context)) {
      result.push_back(std::string{part(jsv.get<JSV_type>())} + " " + part(jsv.get<JSV_user>()) + " " +
                       part(jsv.get<JSV_command>()));
   }
   return result;
}

/**
 * @brief Verify a job using JSV's
 *
 * This function verifies a job specification using one or multiple
 * JSVs. The 'context' string will be used to identify which JSV's
 * should be executed.
 * In commandline clients the string "JSV_CONTEXT_CLIENT" has to be
 * passed to this function. In qmaster context the name of the thread
 * which calls this function has to be provided.
 * If multiple JSVs should be executed then the job specification
 * of 'job' will be passed to the first JSV. This specification might
 * be changed during the verification process. The result will be
 * passed to the second JSV process which might also adjust job
 * specification parameters. This will either continue until the
 * last JSV returns successfully or until a JSV rejects the job.
 * 'job' is input and output parameter. It might either be unchanged,
 * partially changed or completely removed. Therfore 'job' might not be
 * element in a list when the function is called.
 * 'holding_lock' notifies the function that the calling function
 * is holding the global lock. In that case the global lock will be
 * released during the whole verification process, including starting
 * and stopping JSV processes (CS-3422). After that the global
 * lock will be aquired again.
 * This function will return 'true' if the verification process
 * was successful. In that case 'job' contains the job specification
 * of the verified job with all adjustments which might have been
 * requested during the verification process of all JSV's.
 * If the job was rejected by one of the JSVs then the return value
 * of this funtion will be 'false' and the answer list will eiter
 * contain the error reason which was provided by the rejecting JSV
 * script/binary or it will contain a uniform message that the
 * job was rejected due to JSV verification. If the job is acceped
 * or accepted with modifications the returned value will be 'true'.
 * CS-3535: the job is rejected as well when the JSVs of the context cannot be updated to the configured
 * JSV URL, e.g. because the script of a new URL is not executable; no JSV is run then.
 *
 * @param context JSV_CONTEXT_CLIENT or thread name
 * @param job the job (JB); replaced by the modified job when a JSV accepts it
 * @param answer_list answer_list for messages
 * @param holding_lock is the calling thread holding the global lock
 *
 * @return error state true  - success job is accepted or accepted with modifications false - error job is rejected
 *
 * @note MT-NOTE: jsv_do_verify() is MT safe
 */
bool jsv_do_verify(const char *context, ocs::tom::ElementPtr<ocs::tom::JB> &job,
                   ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const bool holding_lock) {
   DENTER(TOP_LAYER);

   bool ret = true;
   jsv_relock_ns = 0;
   jsv_update_ns = 0;

   if (context != nullptr) {
      // CS-3422: the caller's GLOBAL write lock is given up for everything a server JSV needs: updating the
      // JSV list, which may stop a process and wait up to JSV_QUIT_TIMEOUT for it, starting the process, the
      // communication and the restart. None of it uses data the global lock protects: the JSV elements of a
      // worker thread are its own, the JSV list has jsv_mutex, the configuration LOCK_MASTER_CONF, the job and
      // the answer list belong to the request. The lock is taken back at the end, also when something throws.
      std::optional<ocs::uti::ScopedUnlock> global_unlock;
      if (holding_lock) {
         DPRINTF("JSV releases global lock for verification process\n");
         global_unlock.emplace(LOCK_GLOBAL, LOCK_WRITE, nullptr, std::source_location::current());
      }

      // the configured jsv_url in the server context, no value in the client context
      std::optional<std::string> jsv_url;

      /*
       * Depending on the context either provide a nullptr pointer to
       * jsv_list_update or the current setting of the configuration.
       * In the client context this means that the registered jsv_url
       * will be used which was provided at command start via -jsv
       * in the server context the current setting of the jsv_url
       * will be used which is part of the global configuration.
       */
      if (strcmp(context, JSV_CONTEXT_CLIENT) == 0) {
         DPRINTF("JSV client context\n");
      } else {
         jsv_url = mconf_get_jsv_url();
         DPRINTF("JSV server context\n");
      }

      /*
       * update the list of JSV scripts for the current thread
       */
      const uint64_t update_start_ns = jsv_monotonic_ns();
      // CS-3535: a JSV that cannot be updated to the configured URL rejects the job; neither the JSV of the
      // former URL nor no JSV at all may decide on it. The answer list already holds the reason. In the client
      // context no URL is passed, nothing is parsed and the update does not fail.
      if (!jsv_list_update("jsv", context, answer_list, ocs_conf_c_str(jsv_url))) {
         answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_UPDATE_S, context);
         WARNING(MSG_JSV_UPDATE_S, context);
         ret = false;
      }
      jsv_update_ns = jsv_monotonic_ns() - update_start_ns;
      DPRINTF("JSV list for current thread updated\n");

      ocs::uti::ScopedMutex jsv_lock("jsv_list", &jsv_mutex);

      /*
       * execute JSV scripts for this thread
       */
      const ocs::tom::List<ocs::tom::JSV> list(jsv_list);
      const auto jsvs = list.find_all<JSV_context>(context);
      for (auto jsv_next = jsvs.begin(); ret && jsv_next != jsvs.end();) {
         const auto jsv = *jsv_next;
         // the next element is looked up before the lock is released in the body
         ++jsv_next;

         if (!jsv_is_started(jsv)) {
            DPRINTF("JSV is not started\n");
            ret &= jsv_start(jsv, answer_list);
         }
         if (ret) {
            auto new_job = job.get().clone();

            jsv.set<JSV_restart>(false);
            jsv.set<JSV_accept>(false);
            jsv.set<JSV_done>(false);

            // JSV_old_job and JSV_new_job are references: the JSV does not own the jobs
            jsv.set<JSV_old_job>(job.get().raw());
            jsv.set<JSV_new_job>(new_job.get().raw());

            DPRINTF("JSVs local variables initialized for verification run\n");

            /* 
             * A) If we came here and if the JSV which is currenty handled is a server JSV
             *    then the current state is this:
             *   which was hold before communication with JSV 
             *    - holding_lock is true because this code is then executed within the 
             *      master as part of a GDI JOB ADD request. The lock was accquired outside
             *    - jsv_mutex is currently hold because it was accquired above
             *    - jsv_next will always be nullptr because there is only one server JSV
             *      instance which has to be executed,
             *
             * B) If we came here and this code is executed due to a configured client JSV then
             *
             *    - holding_lock is false. There is no global lock in the client code.
             *    - jsv_mutex is currently hold because it was accquired above.    
             *    - jsv_next might be != nullptr when there are other client JSVs which have
             *      to be executed after the one which is currently handled.
             *
             * We can distinguish between case A and B by looking at holding_lock. In case A
             * we can:
             *
             *    - release the mutex_lock immediately because we can be sure that this
             *      loop (while loop where we are currently in) is not executed again because 
             *      there are no other JSVs. It is also true that the JSV will not be removed by 
             *      some other thread, because for Server JSVs, always the worker thread
             *      which executes a JSV, is responsible to stop and remove a JSV. Only exception
             *      is the shutdown phase were this is done during shutdown but during shutdown
             *      phase this is only done when the worker threads have finished all requests.
             *    - do the verify (communication with JSV instance); the global lock was given
             *      up at the start of this function (CS-3422) and is taken back at its end.
             */
            if (holding_lock) {
               jsv_lock.unlock();
            }
            DPRINTF("Client/master will start communication with JSV\n");
            ret &= jsv_do_communication(jsv, answer_list);

            jsv.set<JSV_old_job>(nullptr);
            jsv.set<JSV_new_job>(nullptr);

            if (jsv.get<JSV_accept>()) {
               DPRINTF("JSV accepts job");
               job = std::move(new_job);
               ret = true;
            } else {
               uint32_t jid = new_job->get<JB_job_number>();

               DPRINTF("JSV rejects job\n");
               if (jid == 0) {
                  INFO(MSG_JSV_REJECTED_S, context);
               } else {
                  INFO(MSG_JSV_REJECTED_SU, context, jid);
               }
               ret = false;
               new_job.reset();
            }
            if (jsv.get<JSV_restart>()) {
               bool soft_shutdown = jsv.get<JSV_soft_shutdown>() ? true : false;

               DPRINTF("JSV has to be restarted\n");
               INFO(MSG_JSV_RESTART_S, context);
               ret &= jsv_stop(jsv, answer_list, soft_shutdown);
            }
         }
         if (strcmp(context, JSV_CONTEXT_CLIENT) == 0) {
            ret &= jsv_stop(jsv, answer_list, true);
         } 
      }
      if (jsv_lock.owns_lock()) {
         jsv_lock.unlock();
      }
      if (global_unlock) {
         // CS-3368: the time to take the global lock back is told to the caller's timing
         DPRINTF("JSV acquires global lock which was hold before the verification\n");
         const uint64_t relock_start_ns = jsv_monotonic_ns();
         global_unlock->relock();
         jsv_relock_ns = jsv_monotonic_ns() - relock_start_ns;
      }
   }
   DRETURN(ret);
}

