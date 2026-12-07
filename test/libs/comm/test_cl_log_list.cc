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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib log list (CS-3262)
 *
 * Pins the behaviour of cl_log_list.cc before step 8b of the commlib redesign replaces its container (since
 * step 5c the elements hold std::string):
 *   - LOG-01 the CL_LOG macros queue one element each with message, parameter, level, thread and module, and
 *     cl_log_list_flush() hands them to the flush function in order;
 *   - LOG-02 the log level drops messages above it, CL_LOG_OFF drops all, an invalid level is refused;
 *   - LOG-03 threads started with the log list queue into it, each in its own order;
 *   - LOG-04 CL_LOG_IMMEDIATE flushes on every message, a thread without commlib settings logs into the global
 *     list, and the cleanup flushes with the default writer and leaves no list to log into.
 *   - LOG-05 two threads and the test thread log into one CL_LOG_IMMEDIATE list at CL_LOG_DEBUG concurrently.
 *
 * The test's flush function copies the messages, so the checks see exactly what the commlib queued.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>

#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_raw_list_lock.h"

#include "ocs_module_test.h"

namespace {

   /** @brief A copy of one flushed log message */
   struct Message {
      cl_log_t type;              ///< level
      std::string message;        ///< the message
      std::string parameter;      ///< the parameter, empty when there is none
      std::string thread_name;    ///< name of the logging thread as queued
      std::string module;         ///< "function [file/line]"
      int thread_id;              ///< id of the logging thread
      int thread_state;           ///< state of the logging thread
   };

   /** @brief Guards flushed: the flush function may run in any thread */
   std::mutex flushed_mutex;

   /** @brief The messages the test's flush function received, in flush order */
   std::vector<Message> flushed;

   /** @brief How often the test's flush function was called */
   std::atomic<int> flush_calls{0};

   /**
    * @brief The test's flush function: copies every queued message into flushed and drops it
    *
    * Runs inside the commlib log calls, so it must not log.
    *
    * @param list_p the log list to empty
    * @return CL_RETVAL_OK, or the lock error
    */
   int
   capture_flush(cl_raw_list_t *list_p) {
      ++flush_calls;
      cl::RawListLock list_lock(list_p);
      if (!list_lock.ok()) {
         return list_lock.error();
      }
      const std::lock_guard<std::mutex> guard(flushed_mutex);
      while (const cl_log_list_elem_t *elem = cl_log_list_get_first_elem(list_p)) {
         flushed.push_back({elem->log_type, elem->log_message, elem->log_parameter, elem->log_thread_name,
                            elem->log_module_name, elem->log_thread_id, elem->log_thread_state});
         cl_log_list_del_log(list_p);
      }
      return list_lock.unlock_with_result(CL_RETVAL_OK);
   }

   /**
    * @brief Take the captured messages and start a new capture
    * @return the messages flushed since the last call
    */
   std::vector<Message>
   take_flushed() {
      const std::lock_guard<std::mutex> guard(flushed_mutex);
      std::vector<Message> result;
      result.swap(flushed);
      return result;
   }

   /**
    * @brief Whether a text starts with a prefix
    * @param text the text
    * @param prefix the prefix
    * @return true if text starts with prefix
    */
   bool
   starts_with(const std::string &text, const std::string &prefix) {
      return text.compare(0, prefix.size(), prefix) == 0;
   }

   /** @brief The log list of LOG-01 to LOG-03 */
   cl_raw_list_t *log_list = nullptr;

   /** @brief How many messages each worker of LOG-03 logs */
   constexpr int WORKER_MESSAGES = 50;

   /** @brief How many of the workers of LOG-03 have logged all their messages */
   std::atomic<int> workers_done{0};

   /**
    * @brief The commlib's default cleanup handler with the signature pthread_cleanup_push() expects
    * @param config the settings of the ending thread
    * @return nothing
    */
   void
   default_cleanup(void *config) {
      cl_thread_default_cleanup_function(static_cast<cl_thread_settings_t *>(config));
   }

   /**
    * @brief Thread body of LOG-03: log WORKER_MESSAGES numbered warnings, then wait to be shut down
    *
    * Ends by itself after about 5 s if nobody shuts it down.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   worker_main(void *t_conf) {
      auto *config = static_cast<cl_thread_settings_t *>(t_conf);
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         for (int i = 0; i < WORKER_MESSAGES; ++i) {
            CL_LOG_INT(CL_LOG_WARNING, "worker message", i);
         }
         ++workers_done;
         for (int round = 0; round < 500; ++round) {
            cl_thread_func_testcancel(config);
            cl_thread_wait_for_event(config, 0, 10 * 1000);
         }
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief LOG-01: queue and flush
    * @return nothing
    */
   void
   test_queue_and_flush() {
      const int ret = cl_log_list_setup(&log_list, "application", 0, CL_LOG_FLUSHED, capture_flush);
      const cl_thread_settings_t *creator = cl_thread_get_thread_config();
      CHECK(1, "setup makes the caller the creator thread of the list",
            ret == CL_RETVAL_OK && log_list != nullptr && creator != nullptr && creator->thread_log_list == log_list &&
            creator->thread_state == CL_THREAD_CREATOR && strcmp(creator->thread_name, "application") == 0);
      CHECK(2, "nothing is queued after setup, its own INFO messages are below the initial level CL_LOG_WARNING",
            cl_raw_list_get_elem_count(log_list) == 0);

      CL_LOG(CL_LOG_INFO, "info is dropped");
      CHECK(3, "an INFO message is dropped at the initial level", cl_raw_list_get_elem_count(log_list) == 0);

      const int line = __LINE__ + 1;
      CL_LOG(CL_LOG_WARNING, "plain warning");
      CL_LOG_STR(CL_LOG_ERROR, "error with text", "the text");
      CL_LOG_INT(CL_LOG_WARNING, "number", 42);
      CL_LOG_STR_STR_INT(CL_LOG_WARNING, "two texts and a number", "a", nullptr, 7);
      CL_LOG_STR(CL_LOG_WARNING, "empty text", "");
      CHECK(4, "five messages at WARNING and ERROR are queued, none flushed",
            cl_raw_list_get_elem_count(log_list) == 5 && flush_calls == 0);

      const cl_log_list_elem_t *first = cl_log_list_get_first_elem(log_list);
      const std::string module_prefix = std::string(__func__) + " [test_cl_log_list.cc/" + std::to_string(line) + "]";
      CHECK(5, "the first element holds message, level, creator thread and \"function [file/line]\"",
            first != nullptr && first->log_message == "plain warning" && first->log_parameter.empty() &&
            first->log_type == CL_LOG_WARNING && first->log_thread_id == 0 &&
            first->log_thread_state == CL_THREAD_CREATOR && starts_with(first->log_thread_name, "application (t@") &&
            first->log_module_name == module_prefix);

      CHECK(6, "cl_log_list_flush() calls the flush function and empties the list",
            cl_log_list_flush() == CL_RETVAL_OK && flush_calls == 1 && cl_raw_list_get_elem_count(log_list) == 0);
      const std::vector<Message> got = take_flushed();
      CHECK(7, "the flush function gets the messages in log order",
            got.size() == 5 && got[0].message == "plain warning" && got[1].message == "error with text" &&
            got[2].message == "number" && got[3].message == "two texts and a number" &&
            got[4].message == "empty text");
      CHECK(8, "the parameters are the text, the number, \"\\\"a/nullptr/7\\\"\" and empty for an empty text",
            got.size() == 5 && got[0].parameter.empty() && got[1].parameter == "the text" && got[2].parameter == "42" &&
            got[3].parameter == "\"a/nullptr/7\"" && got[4].parameter.empty());
      CHECK(9, "the levels are kept", got.size() == 5 && got[1].type == CL_LOG_ERROR && got[2].type == CL_LOG_WARNING);
      CHECK(10, "removing from an empty log list is CL_RETVAL_THREAD_NOT_FOUND",
            cl_log_list_del_log(log_list) == CL_RETVAL_THREAD_NOT_FOUND);
   }

   /**
    * @brief LOG-02: log levels
    * @return nothing
    */
   void
   test_levels() {
      CHECK(11, "the level names are -, E, W, I, D and ? for anything else",
            strcmp(cl_log_list_convert_type_id(CL_LOG_OFF), "-") == 0 &&
            strcmp(cl_log_list_convert_type_id(CL_LOG_ERROR), "E") == 0 &&
            strcmp(cl_log_list_convert_type_id(CL_LOG_WARNING), "W") == 0 &&
            strcmp(cl_log_list_convert_type_id(CL_LOG_INFO), "I") == 0 &&
            strcmp(cl_log_list_convert_type_id(CL_LOG_DEBUG), "D") == 0 &&
            strcmp(cl_log_list_convert_type_id(static_cast<cl_log_t>(CL_LOG_DEBUG + 1)), "?") == 0);

      CHECK(12, "the level is set to CL_LOG_DEBUG", cl_log_list_set_log_level(log_list, CL_LOG_DEBUG) == CL_RETVAL_OK);
      cl_log_list_flush();
      take_flushed();
      CL_LOG(CL_LOG_DEBUG, "debug message");
      cl_log_list_flush();
      std::vector<Message> got = take_flushed();
      CHECK(13, "at CL_LOG_DEBUG a DEBUG message is queued",
            got.size() == 1 && got[0].message == "debug message" && got[0].type == CL_LOG_DEBUG);

      cl_log_list_set_log_level(log_list, CL_LOG_OFF);
      cl_log_list_flush();
      got = take_flushed();
      CHECK(14, "the change is logged at INFO under the old level",
            got.size() == 1 && got[0].message == "setting loglevel to" && got[0].parameter == "-" &&
            got[0].type == CL_LOG_INFO);
      CL_LOG(CL_LOG_ERROR, "error at level off");
      CHECK(15, "at CL_LOG_OFF even an ERROR message is dropped", cl_raw_list_get_elem_count(log_list) == 0);

      CHECK(16, "an invalid level and a nullptr list are CL_RETVAL_PARAMS",
            cl_log_list_set_log_level(log_list, static_cast<cl_log_t>(CL_LOG_DEBUG + 1)) == CL_RETVAL_PARAMS &&
            cl_log_list_set_log_level(nullptr, CL_LOG_INFO) == CL_RETVAL_PARAMS);
      CL_LOG(CL_LOG_ERROR, "error after a refused level");
      CHECK(17, "a refused level leaves the level as it was", cl_raw_list_get_elem_count(log_list) == 0);

      cl_log_list_set_log_level(log_list, CL_LOG_WARNING);
      CL_LOG(CL_LOG_INFO, "info at warning");
      CL_LOG(CL_LOG_WARNING, "warning at warning");
      cl_log_list_flush();
      got = take_flushed();
      CHECK(18, "back at CL_LOG_WARNING only the WARNING message is queued",
            got.size() == 1 && got[0].message == "warning at warning");
   }

   /**
    * @brief LOG-03: threads log into the list they were started with
    * @return nothing
    */
   void
   test_threads() {
      const int calls_before = flush_calls;
      cl_raw_list_t *thread_list = nullptr;
      cl_thread_list_setup(&thread_list, "thread list");
      cl_thread_settings_t *settings = nullptr;
      const bool created =
              cl_thread_list_create_thread(thread_list, &settings, log_list, "1st worker", 1, worker_main, nullptr,
                                           nullptr, CL_TT_USER1) == CL_RETVAL_OK &&
              cl_thread_list_create_thread(thread_list, &settings, log_list, "2nd worker", 2, worker_main, nullptr,
                                           nullptr, CL_TT_USER1) == CL_RETVAL_OK;
      CHECK(21, "two workers start with the log list", created && settings->thread_log_list == log_list);
      for (int i = 0; i < 500 && workers_done < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(22, "both workers logged all their messages", workers_done == 2);
      CHECK(23, "the messages are queued, not flushed",
            cl_raw_list_get_elem_count(log_list) == 2 * WORKER_MESSAGES && flush_calls == calls_before);
      while (cl_thread_settings_t *thread = cl_thread_list_get_first_thread(thread_list)) {
         if (cl_thread_list_delete_thread(thread_list, thread) != CL_RETVAL_OK) {
            break;
         }
      }
      cl_thread_list_cleanup(&thread_list);
      CHECK(24, "the workers are shut down", thread_list == nullptr);

      cl_log_list_flush();
      const std::vector<Message> got = take_flushed();
      std::array<int, 3> next{};
      bool in_order = true;
      bool named = true;
      for (const Message &m : got) {
         if (m.message != "worker message" || m.thread_id < 1 || m.thread_id > 2) {
            continue;
         }
         in_order = in_order && m.parameter == std::to_string(next[m.thread_id]++);
         named = named && starts_with(m.thread_name, m.thread_id == 1 ? "1st worker (t@" : "2nd worker (t@");
      }
      CHECK(25, "each worker's messages arrive complete and in its own order",
            in_order && next[1] == WORKER_MESSAGES && next[2] == WORKER_MESSAGES);
      CHECK(26, "each message carries the name and id of its worker", named);
   }

   /**
    * @brief LOG-04: immediate flushing, a thread without commlib settings, and the cleanup
    * @return nothing
    */
   void
   test_immediate_and_cleanup() {
      CL_LOG(CL_LOG_WARNING, "left for the cleanup");
      const int calls_before = flush_calls;
      CHECK(31, "the cleanup frees the list and the caller's creator settings",
            cl_log_list_cleanup(&log_list) == CL_RETVAL_OK && log_list == nullptr &&
            cl_thread_get_thread_config() == nullptr);
      CHECK(32, "the cleanup does not hand what is left to the flush function (the default writer prints it)",
            flush_calls == calls_before && take_flushed().empty());
      CHECK(33, "without a log list a message is CL_RETVAL_LOG_NO_LOGLIST",
            cl_log_list_log(CL_LOG_ERROR, __LINE__, __func__, __FILE__, "no list", nullptr) ==
            CL_RETVAL_LOG_NO_LOGLIST);

      cl_raw_list_t *immediate = nullptr;
      CHECK(34, "a list with CL_LOG_IMMEDIATE is set up",
            cl_log_list_setup(&immediate, "immediate", 7, CL_LOG_IMMEDIATE, capture_flush) == CL_RETVAL_OK);
      cl_raw_list_t *kept = immediate;
      CHECK(35, "a second setup into the set pointer is CL_RETVAL_PARAMS",
            cl_log_list_setup(&immediate, "again", 8, CL_LOG_IMMEDIATE, capture_flush) == CL_RETVAL_PARAMS &&
            immediate == kept);
      take_flushed();
      CL_LOG(CL_LOG_WARNING, "immediate 1");
      const bool flushed_at_once = cl_raw_list_get_elem_count(immediate) == 0;
      CL_LOG(CL_LOG_WARNING, "immediate 2");
      std::vector<Message> got = take_flushed();
      CHECK(36, "each message is flushed when it is logged",
            flushed_at_once && cl_raw_list_get_elem_count(immediate) == 0 && got.size() == 2 &&
            got[0].message == "immediate 1" && got[1].message == "immediate 2" && got[0].thread_id == 7);

      int foreign_result = CL_RETVAL_UNKNOWN;
      std::thread foreign([&foreign_result] {
         foreign_result =
                 cl_log_list_log(CL_LOG_WARNING, __LINE__, __func__, __FILE__, "from a foreign thread", nullptr);
      });
      foreign.join();
      got = take_flushed();
      CHECK(37, "a thread without commlib settings logs into the global list as \"unknown\" with id -1",
            foreign_result == CL_RETVAL_OK && got.size() == 1 && got[0].message == "from a foreign thread" &&
            starts_with(got[0].thread_name, "unknown (t@") && got[0].thread_id == -1 && got[0].thread_state == -1);
      CHECK(38, "the immediate list is cleaned up", cl_log_list_cleanup(&immediate) == CL_RETVAL_OK &&
                                                    immediate == nullptr);
      CHECK(39, "cleanup of a nullptr list is CL_RETVAL_PARAMS",
            cl_log_list_cleanup(&immediate) == CL_RETVAL_PARAMS && cl_log_list_cleanup(nullptr) == CL_RETVAL_PARAMS);
   }

   /**
    * @brief LOG-05: two threads log into a CL_LOG_IMMEDIATE list at CL_LOG_DEBUG at the same time
    * @return nothing
    */
   void
   test_concurrent_immediate() {
      cl_raw_list_t *concurrent = nullptr;
      const bool set_up = cl_log_list_setup(&concurrent, "concurrent", 0, CL_LOG_IMMEDIATE, capture_flush) ==
                          CL_RETVAL_OK && cl_log_list_set_log_level(concurrent, CL_LOG_DEBUG) == CL_RETVAL_OK;
      CHECK(41, "a CL_LOG_IMMEDIATE list at CL_LOG_DEBUG is set up", set_up);
      take_flushed();
      workers_done = 0;

      // at CL_LOG_DEBUG the commlib's own messages of thread setup, lookup and shutdown go into the list as well,
      // from the test thread and the workers, while other list locks are held
      cl_raw_list_t *thread_list = nullptr;
      cl_thread_list_setup(&thread_list, "thread list");
      cl_thread_settings_t *settings = nullptr;
      const bool created =
              cl_thread_list_create_thread(thread_list, &settings, concurrent, "1st worker", 1, worker_main, nullptr,
                                           nullptr, CL_TT_USER1) == CL_RETVAL_OK &&
              cl_thread_list_create_thread(thread_list, &settings, concurrent, "2nd worker", 2, worker_main, nullptr,
                                           nullptr, CL_TT_USER1) == CL_RETVAL_OK;
      for (int i = 0; i < 500 && workers_done < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(42, "both workers start and log all their messages", created && workers_done == 2);
      while (cl_thread_settings_t *thread = cl_thread_list_get_first_thread(thread_list)) {
         if (cl_thread_list_delete_thread(thread_list, thread) != CL_RETVAL_OK) {
            break;
         }
      }
      cl_thread_list_cleanup(&thread_list);
      CHECK(43, "nothing is left queued, every message was flushed when it was logged",
            cl_raw_list_get_elem_count(concurrent) == 0);

      const std::vector<Message> got = take_flushed();
      std::array<int, 3> next{};
      bool in_order = true;
      bool commlib_messages = false;
      for (const Message &m : got) {
         if (m.message == "worker message" && m.thread_id >= 1 && m.thread_id <= 2) {
            in_order = in_order && m.parameter == std::to_string(next[m.thread_id]++);
         } else {
            commlib_messages = true;
         }
      }
      CHECK(44, "each worker's messages are flushed exactly once and in its own order",
            in_order && next[1] == WORKER_MESSAGES && next[2] == WORKER_MESSAGES);
      CHECK(45, "the commlib's own DEBUG and INFO messages were logged and flushed too", commlib_messages);
      CHECK(46, "the list is cleaned up", cl_log_list_cleanup(&concurrent) == CL_RETVAL_OK && concurrent == nullptr);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   // the variable overrides every log level the test sets
   unsetenv("SGE_COMMLIB_DEBUG");
   return ocs::module_test::run(argc, argv, {
      {"LOG-01", "log list queue and flush (CS-3262)",
       "the CL_LOG macros queue one element each with message, parameter, level, thread and origin; "
       "cl_log_list_flush() hands them to the application's flush function in log order",
       {"set up a log list with CL_LOG_FLUSHED and the test's flush function",
        "log an INFO message and five WARNING or ERROR messages through the four macros", "flush"},
       "the INFO message is dropped, the five are queued with the exact fields and flushed in order",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, test_queue_and_flush},
      {"LOG-02", "log list levels (CS-3262)",
       "cl_log_list_set_log_level() sets the level above which messages are dropped and refuses an invalid one",
       {"log at CL_LOG_DEBUG, at CL_LOG_OFF, after an invalid level and back at CL_LOG_WARNING"},
       "messages above the level and all messages at CL_LOG_OFF are dropped, the invalid level is CL_RETVAL_PARAMS",
       {}, {11, 12, 13, 14, 15, 16, 17, 18}, test_levels},
      {"LOG-03", "log list and threads (CS-3262)",
       "threads started with the log list queue their messages into it, each in its own order",
       {"start two workers with the log list, each logs 50 numbered warnings", "shut them down and flush"},
       "all 100 messages arrive, each worker's numbered 0..49 in order and named after it",
       {}, {21, 22, 23, 24, 25, 26}, test_threads},
      {"LOG-04", "immediate flushing and cleanup (CS-3262)",
       "the cleanup writes leftovers with the default writer and unsets the creator settings; CL_LOG_IMMEDIATE "
       "flushes on every message; a thread without commlib settings logs into the global list",
       {"queue a message and clean up the list", "log without a list", "set up a list with CL_LOG_IMMEDIATE",
        "log twice, then from a foreign thread", "clean up"},
       "the cleanup succeeds without calling the flush function, logging without a list is "
       "CL_RETVAL_LOG_NO_LOGLIST, immediate messages are flushed at once, the foreign one as \"unknown\" with id -1",
       {}, {31, 32, 33, 34, 35, 36, 37, 38, 39}, test_immediate_and_cleanup},
      {"LOG-05", "concurrent logging with immediate flushing (CS-3262)",
       "two threads and the test thread log into one CL_LOG_IMMEDIATE list at CL_LOG_DEBUG at the same time, the "
       "commlib's own messages included; each message is flushed once, each thread's in its order",
       {"set up a CL_LOG_IMMEDIATE list at CL_LOG_DEBUG", "start two workers with it, each logs 50 numbered warnings",
        "shut them down and clean up"},
       "all 100 worker messages are flushed once and in order, nothing stays queued, the list is cleaned up",
       {}, {41, 42, 43, 44, 45, 46}, test_concurrent_immediate},
   });
}
