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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The commlib log message queue
 */


#include <cstdio>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>
#include <unistd.h>

#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_stdlib.h"

#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_util.h"

/** @brief Guards #global_cl_log_list, and is held while an application thread logs to or flushes that list */
static pthread_mutex_t global_cl_log_list_mutex = PTHREAD_MUTEX_INITIALIZER;
/** @brief The log list of application threads: the one set up last and not cleaned up yet */
static ocs::comm::LogList *global_cl_log_list = nullptr;

/** @brief Marks #global_cl_log_level when there is no #global_cl_log_list */
static constexpr int OCS_CL_LOG_NO_GLOBAL_LIST = -1;
/** @brief Level of #global_cl_log_list, or #OCS_CL_LOG_NO_GLOBAL_LIST
 *
 * Only written while #global_cl_log_list_mutex is held, together with #global_cl_log_list or its level. An
 * application thread reads it without the mutex to drop a message that the global list would not take, without a
 * system call and without the mutex; it never dereferences the list for that.
 */
static std::atomic<int> global_cl_log_level{OCS_CL_LOG_NO_GLOBAL_LIST};

/** @brief Unlocked check whether the global log list may take a message of a level
 *
 * Reads #global_cl_log_level only. A level changed concurrently may be seen late, as with the locked check; a
 * message that passes here is checked again under #global_cl_log_list_mutex before it is queued.
 *
 * @param log_type the level of the message
 * @return true if there is a global log list and its level is not #CL_LOG_OFF and at least @p log_type
 */
static bool ocs_cl_log_list_global_may_pass(const cl_log_t log_type) {
   const int level = global_cl_log_level.load(std::memory_order_relaxed);
   return level != OCS_CL_LOG_NO_GLOBAL_LIST && level != CL_LOG_OFF && level >= log_type;
}

/** @brief The default flush function: write a batch of log messages to stdout
 * @param entries the messages in the order they were logged
 * @return #CL_RETVAL_OK
 */
static int ocs_cl_log_list_print(const std::vector<ocs::comm::LogEntry> &entries) {
   for (const ocs::comm::LogEntry &entry : entries) {
      struct timeval now{};
      gettimeofday(&now, nullptr);

      printf("%-76s|", entry.module_name.c_str());
      if (entry.parameter.empty()) {
         printf("%10ld.%-6ld|%35s|%s|%s| %s\n", static_cast<long>(now.tv_sec), static_cast<long>(now.tv_usec),
                entry.thread_name.c_str(), cl_thread_convert_state_id(entry.thread_state),
                cl_log_list_convert_type_id(entry.type), entry.message.c_str());
      } else {
         printf("%10ld.%-6ld|%35s|%s|%s| %s %s\n", static_cast<long>(now.tv_sec), static_cast<long>(now.tv_usec),
                entry.thread_name.c_str(), cl_thread_convert_state_id(entry.thread_state),
                cl_log_list_convert_type_id(entry.type), entry.message.c_str(), entry.parameter.c_str());
      }
      fflush(stdout);
   }
   return CL_RETVAL_OK;
}

/** @brief Find out whether the calling thread's log list takes a message of a level
 *
 * A commlib thread uses its own log list. An application thread inside a flush function uses the list being
 * flushed, any other application thread the global one; the global list is only read while
 * #global_cl_log_list_mutex is held, because cl_log_list_cleanup() deletes it right after it has reset
 * #global_cl_log_list under that mutex.
 *
 * @param log_type the level of the message
 * @param do_log set to true if the message is to be queued
 * @return #CL_RETVAL_OK, or #CL_RETVAL_LOG_NO_LOGLIST for a commlib thread without a log list
 */
static int ocs_cl_log_list_check_level(const cl_log_t log_type, bool &do_log) {
   do_log = false;
   if (const cl_thread_settings_t *thread_config = cl_thread_get_thread_config(); thread_config != nullptr) {
      if (thread_config->thread_log_list == nullptr) {
         return CL_RETVAL_LOG_NO_LOGLIST;
      }
      do_log = thread_config->thread_log_list->passes(log_type);
   } else if (const ocs::comm::LogList *flushing = ocs::comm::LogList::current_flush(); flushing != nullptr) {
      // the flushing thread holds global_cl_log_list_mutex already when it flushes the global list
      do_log = flushing->passes(log_type);
   } else {
      /* TODO: This happens to threads of application which have not started commlib setup function. A thread
       *       config should be provided for these threads, or the application should use commlib threads
       *       ( lists/thread module ) */
      if (!ocs_cl_log_list_global_may_pass(log_type)) {
         return CL_RETVAL_OK;  // the global list would not take it, no need for the mutex
      }
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      if (global_cl_log_list != nullptr) {
         do_log = global_cl_log_list->passes(log_type);
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Build one log entry
 * @param thread_name name of the logging thread, with its pthread id and the process id
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the source file it came from, reduced to its base name
 * @param thread_id id of the logging thread
 * @param thread_state state of the logging thread
 * @param log_type the level
 * @param message the message
 * @param parameter additional text, may be nullptr; nullptr and an empty string both mean "no parameter"
 * @return the entry
 */
static ocs::comm::LogEntry ocs_cl_log_list_make_entry(const char *thread_name, const int line,
                                                      const char *function_name, const char *module_name,
                                                      const int thread_id, const int thread_state,
                                                      const cl_log_t log_type, const char *message,
                                                      const char *parameter) {
   /* this is   b a s e n a m e ( )  */
   const char *mod_name_start = strrchr(module_name, '/');
   mod_name_start = mod_name_start != nullptr ? mod_name_start + 1 : module_name;

   ocs::comm::LogEntry entry;
   if (parameter != nullptr) {
      entry.parameter = parameter;
   }
   entry.message = message;
   entry.thread_name = thread_name;
   entry.module_name = std::string(function_name) + " [" + mod_name_start + "/" + std::to_string(line) + "]";
   entry.thread_id = thread_id;
   entry.thread_state = thread_state;
   entry.type = log_type;
   return entry;
}

/** @brief The name of a log level
 * @param id the level
 * @return its name, e.g. `"W"`
 */
const char *cl_log_list_convert_type_id(cl_log_t id) {  /* CR check */

   switch (id) {
      case CL_LOG_OFF:
         return "-";
      case CL_LOG_ERROR:
         return "E";
      case CL_LOG_WARNING:
         return "W";
      case CL_LOG_INFO:
         return "I";
      case CL_LOG_DEBUG:
         return "D";
      default:
         return "?";
   }
}

/** @brief Set the level up to which messages are queued
 *
 * The environment variable `SGE_COMMLIB_DEBUG` overrides @p new_log_level.
 *
 * When @p list_p is the global log list, the level copy that application threads check without the mutex is
 * updated as well, under #global_cl_log_list_mutex.
 *
 * @param list_p the log list
 * @param new_log_level the new level
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a missing list or a level out of range
 */
int cl_log_list_set_log_level(ocs::comm::LogList *list_p, cl_log_t new_log_level) {  /* CR check */
   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* check for environment variable SGE_COMMLIB_DEBUG */
   cl_log_t log_level = new_log_level;
   if (const char *env_sge_commlib_debug = getenv("SGE_COMMLIB_DEBUG"); env_sge_commlib_debug != nullptr) {
      log_level = (cl_log_t) cl_util_get_ulong_value(env_sge_commlib_debug);
   }

   if (log_level < CL_LOG_OFF || log_level > CL_LOG_DEBUG) {
      CL_LOG(CL_LOG_ERROR, "undefined log level");
      return CL_RETVAL_PARAMS;
   }

   CL_LOG_STR(CL_LOG_INFO, "setting loglevel to", cl_log_list_convert_type_id(log_level));
   list_p->set_level(log_level);
   {
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      if (list_p == global_cl_log_list) {
         global_cl_log_level.store(list_p->level(), std::memory_order_relaxed);
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Create a log list
 *
 * The calling thread gets settings as the list's creator (cl_thread_setup() makes them its thread config), and
 * the list becomes the global log list that application threads log to.
 *
 * @param list_p receives the new list; must point at a nullptr
 * @param creator_name name of the creating thread
 * @param creator_id id of the creating thread
 * @param flush_type when queued messages are written out
 * @param flush_func the application's writer, nullptr for the default that prints to stdout; it gets the
 *                   messages without the list lock, see ocs::comm::LogList for what it may do
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a bad argument, else the error of cl_thread_setup(); out
 *         of memory terminates the process (CS-3105)
 */
int cl_log_list_setup(ocs::comm::LogList **list_p, const char *creator_name, int creator_id,
                      cl_log_list_flush_method_t flush_type, cl_log_func_t flush_func) {
   if (list_p == nullptr || creator_name == nullptr) {
      /* parameter error */
      return CL_RETVAL_PARAMS;
   }

   if (*list_p != nullptr) {
      /* the list is already initialized */
      return CL_RETVAL_PARAMS;
   }

   // out of memory terminates the process (CS-3105); freed by cl_log_list_cleanup()
   auto *creator_settings = ocs::uti::create<cl_thread_settings_t>();

   auto *list = new ocs::comm::LogList(flush_type, flush_func != nullptr ? flush_func : ocs_cl_log_list_print,
                                       creator_settings);

   /* check for environment variable SGE_COMMLIB_DEBUG */
   if (const char *env_sge_commlib_debug = getenv("SGE_COMMLIB_DEBUG"); env_sge_commlib_debug != nullptr) {
      list->set_level((cl_log_t) cl_util_get_ulong_value(env_sge_commlib_debug));
   }

   /* setup creator thread information */
   if (const int ret_val = cl_thread_setup(creator_settings, list, creator_name, creator_id, nullptr, nullptr,
                                           nullptr, CL_TT_CREATOR);
       ret_val != CL_RETVAL_OK) {
      cl_thread_cleanup(creator_settings);
      if (cl_thread_get_thread_config() == creator_settings) {
         cl_thread_unset_thread_config();
      }
      delete list;
      ocs::uti::destroy(creator_settings);
      return ret_val;
   }

   *list_p = list;

   CL_LOG(CL_LOG_INFO, "cl_log_list_setup() complete");
   switch (flush_type) {
      case CL_LOG_FLUSHED:
         CL_LOG(CL_LOG_INFO, "log entries are flushed by application");
         break;
      case CL_LOG_IMMEDIATE:
         CL_LOG(CL_LOG_INFO, "log entires are flushed immediate");
         break;
   }

   {
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      global_cl_log_list = list;
      global_cl_log_level.store(list->level(), std::memory_order_relaxed);
   }

   return CL_RETVAL_OK;
}

/** @brief Flush what is queued and delete the log list
 *
 * The list stops being the global log list first; an application thread that is flushing it holds
 * #global_cl_log_list_mutex, so the cleanup waits for that flush to end. The final flush is serialised with any
 * other flush of the list by the list's flush mutex.
 *
 * cl_log_list_setup() made the creator settings the calling thread's own thread config. When that entry still
 * points to the settings freed here, it is cleared, so that a later `CL_LOG*` or cl_log_list_setup() of the
 * thread does not use freed memory. Only the entry of the calling thread can be cleared, so the list has to be
 * cleaned up by the thread that set it up; cl_com_cleanup_commlib() deletes the thread config key beforehand
 * anyway. Commlib threads that log to the list must be gone before. What the flush function logs during the last
 * flushes is written by up to three rounds; whatever it still logs after that is dropped with the list.
 *
 * @param list_p the list, set to nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a missing list, else the error of cl_thread_cleanup()
 */
int cl_log_list_cleanup(ocs::comm::LogList **list_p) {          /* CR check */
   if (list_p == nullptr || *list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   ocs::comm::LogList *list = *list_p;

   {
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      if (global_cl_log_list == list) {
         global_cl_log_list = nullptr;
         global_cl_log_level.store(OCS_CL_LOG_NO_GLOBAL_LIST, std::memory_order_relaxed);
      }
   }

   /* cleanup creator thread */
   cl_thread_settings_t *creator_settings = list->creator_settings();
   const int ret_val = cl_thread_cleanup(creator_settings);

   // the creator settings are freed below, the calling thread must not keep them as its thread config
   if (creator_settings != nullptr && cl_thread_get_thread_config() == creator_settings) {
      cl_thread_unset_thread_config();
   }

   // what the flush function logs itself is queued again; a few rounds write it, anything beyond is dropped
   for (int round = 0; round < 3 && list->size() > 0; ++round) {
      list->flush();
   }

   delete list;
   *list_p = nullptr;
   ocs::uti::destroy(creator_settings);

   return ret_val;
}

/** @brief Queue one log message
 *
 * Behind #CL_LOG. Appends and returns; with #CL_LOG_IMMEDIATE the list is flushed right after, otherwise
 * nothing is written here, so a thread holding a connection lock never blocks on the log file. Called from
 * inside a flush function, the message is only queued in the list being flushed (for an application thread) or
 * in the thread's own list, and written by the next flush. An application thread first checks the level copy
 * of the global list without the mutex, so a message below the level costs neither getpid() nor the mutex.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param log_param additional text, may be nullptr
 * @return #CL_RETVAL_OK when the message was queued or dropped by the level, #CL_RETVAL_PARAMS for a missing
 *         argument, #CL_RETVAL_LOG_NO_LOGLIST when the calling thread has no log list; the result of an
 *         immediate flush is not reported, as before
 */
int
cl_log_list_log(cl_log_t log_type, int line, const char *function_name, const char *module_name, const char *log_text,
                const char *log_param) {
   if (log_text == nullptr || module_name == nullptr || function_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   char help[64];

   /* get the thread configuration for the calling thread */
   if (const cl_thread_settings_t *thread_config = cl_thread_get_thread_config(); thread_config != nullptr) {
      ocs::comm::LogList *list = thread_config->thread_log_list;
      if (list == nullptr) {
         return CL_RETVAL_LOG_NO_LOGLIST;
      }
      if (!list->passes(log_type)) {
         return CL_RETVAL_OK;  /* message log doesn't match current log level or is switched off */
      }

      snprintf(help, sizeof(help), "%s (t@%ld/pid=%ld)", thread_config->thread_name.c_str(),
               (unsigned long) pthread_self(), (unsigned long) getpid());
      list->append(ocs_cl_log_list_make_entry(help, line, function_name, module_name, thread_config->thread_id,
                                              thread_config->thread_state.load(std::memory_order_relaxed), log_type,
                                              log_text, log_param));
      if (list->flush_type() == CL_LOG_IMMEDIATE) {
         list->flush();
      }
      return CL_RETVAL_OK;
   }

   if (ocs::comm::LogList *flushing = ocs::comm::LogList::current_flush(); flushing != nullptr) {
      // logged by a flush function: only queued, the flushing thread may hold global_cl_log_list_mutex already
      if (flushing->passes(log_type)) {
         snprintf(help, sizeof(help), "unknown (t@%ld/pid=%ld)", (unsigned long) pthread_self(),
                  (unsigned long) getpid());
         flushing->append(ocs_cl_log_list_make_entry(help, line, function_name, module_name, -1, -1, log_type,
                                                     log_text, log_param));
      }
      return CL_RETVAL_OK;
   }

   /* TODO 2 of 2 :
    *  This happens to threads of application which have not started
    *  commlib setup function. A thread config should be provided for these
    *  threads, or the application should use commlib threads ( lists/thread module )
    */
   // unlocked fast path: a message the global list would not take costs neither getpid() nor the mutex
   const int global_level = global_cl_log_level.load(std::memory_order_relaxed);
   if (global_level == OCS_CL_LOG_NO_GLOBAL_LIST) {
      return CL_RETVAL_LOG_NO_LOGLIST;
   }
   if (global_level == CL_LOG_OFF || global_level < log_type) {
      return CL_RETVAL_OK;  /* message log doesn't match current log level or is switched off */
   }

   // held until the message is queued and, with CL_LOG_IMMEDIATE, flushed
   ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
   if (global_cl_log_list == nullptr) {
      return CL_RETVAL_LOG_NO_LOGLIST;
   }
   if (!global_cl_log_list->passes(log_type)) {
      return CL_RETVAL_OK;  /* message log doesn't match current log level or is switched off */
   }
   snprintf(help, sizeof(help), "unknown (t@%ld/pid=%ld)", (unsigned long) pthread_self(), (unsigned long) getpid());
   global_cl_log_list->append(ocs_cl_log_list_make_entry(help, line, function_name, module_name, -1, -1, log_type,
                                                         log_text, log_param));
   if (global_cl_log_list->flush_type() == CL_LOG_IMMEDIATE) {
      global_cl_log_list->flush();
   }
   return CL_RETVAL_OK;
}

/** @brief Queue one log message with two strings and a number appended
 *
 * Behind #CL_LOG_STR_STR_INT.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param log_1 first string
 * @param log_2 second string
 * @param log_3 the number
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_log_ssi(cl_log_t log_type, int line, const char *function_name, const char *module_name,
                        const char *log_text,
                        const char *log_1, const char *log_2, int log_3) {
   bool do_log = false;
   if (const int ret_val = ocs_cl_log_list_check_level(log_type, do_log); ret_val != CL_RETVAL_OK || !do_log) {
      return ret_val;
   }

   char my_buffer[512];
   snprintf(my_buffer, sizeof(my_buffer), "\"%s/%s/%d\"", log_1 != nullptr ? log_1 : "nullptr",
            log_2 != nullptr ? log_2 : "nullptr", log_3);
   return cl_log_list_log(log_type, line, function_name, module_name, log_text, my_buffer);
}

/** @brief Queue one log message with a number appended
 *
 * Behind #CL_LOG_INT.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param param the number
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_log_int(cl_log_t log_type, int line, const char *function_name, const char *module_name,
                        const char *log_text, int param) {
   bool do_log = false;
   if (const int ret_val = ocs_cl_log_list_check_level(log_type, do_log); ret_val != CL_RETVAL_OK || !do_log) {
      return ret_val;
   }

   char my_int_buffer[512];
   snprintf(my_int_buffer, sizeof(my_int_buffer), "%d", param);
   return cl_log_list_log(log_type, line, function_name, module_name, log_text, my_int_buffer);
}

/** @brief Write out what is queued in the calling thread's log list
 *
 * A commlib thread flushes its own log list. Any other thread flushes the global one, and holds
 * #global_cl_log_list_mutex for the whole flush, so that cl_log_list_cleanup() cannot delete the list under it.
 * Called from inside a flush function it does nothing: what is queued is written by the next flush.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_LOG_NO_LOGLIST when the calling thread has no log list, else the
 *         result of the flush function
 */
int cl_log_list_flush() {        /* CR check */
   if (const cl_thread_settings_t *thread_config = cl_thread_get_thread_config(); thread_config != nullptr) {
      /* This is a commlib internal thread use thread config */
      if (thread_config->thread_log_list == nullptr) {
         return CL_RETVAL_LOG_NO_LOGLIST;
      }
      return thread_config->thread_log_list->flush();
   }

   if (ocs::comm::LogList::current_flush() != nullptr) {
      // the flushing thread may hold global_cl_log_list_mutex already
      return CL_RETVAL_OK;
   }

   /* This thread has had no setup by commlib, it must be an application thread */
   ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
   if (global_cl_log_list == nullptr) {
      return CL_RETVAL_LOG_NO_LOGLIST;
   }
   return global_cl_log_list->flush();
}
