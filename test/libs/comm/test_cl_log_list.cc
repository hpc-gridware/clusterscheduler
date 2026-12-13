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
 * Since step 8d of the commlib redesign the log list is an ocs::comm::LogList on a std::vector; a flush swaps the
 * queued entries out under the list lock and hands them to the flush function without it, serialised by a flush
 * mutex of its own:
 *   - LOG-01 the CL_LOG macros queue one entry each with message, parameter, level, thread and module, and
 *     cl_log_list_flush() hands them to the flush function in order;
 *   - LOG-02 the log level drops messages above it, CL_LOG_OFF drops all, an invalid level is refused;
 *   - LOG-03 threads started with the log list queue into it, each in its own order;
 *   - LOG-04 CL_LOG_IMMEDIATE flushes on every message, a thread without commlib settings logs into the global
 *     list, and the cleanup hands what is left to the flush function and leaves no list to log into;
 *   - LOG-05 two threads and the test thread log into one CL_LOG_IMMEDIATE list at CL_LOG_DEBUG concurrently;
 *   - LOG-06 two threads that log and flush at the same time get their batches written in log order;
 *   - LOG-07 a flush function that logs and flushes itself neither deadlocks nor recurses;
 *   - LOG-08 a thread that logs and flushes while the list is cleaned up loses no message and never reaches the
 *     flush function after the cleanup;
 *   - LOG-09 an application thread drops a message below the global list's level without the global log list
 *     mutex, even while another thread flushes that list, and the unlocked level copy follows level changes and
 *     the cleanup (CS-3532).
 *
 * The test's flush function copies the messages, so the checks see exactly what the commlib queued.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>

#include "comm/lists/cl_lists.h"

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
    * @brief The test's flush function: copies every message of the batch into flushed
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   capture_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      ++flush_calls;
      const std::lock_guard<std::mutex> guard(flushed_mutex);
      for (const ocs::comm::LogEntry &entry : entries) {
         flushed.push_back({entry.type, entry.message, entry.parameter, entry.thread_name, entry.module_name,
                            entry.thread_id, entry.thread_state});
      }
      return CL_RETVAL_OK;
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
   ocs::comm::LogList *log_list = nullptr;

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
            creator->thread_state == CL_THREAD_CREATOR && creator->thread_name == "application");
      CHECK(2, "nothing is queued after setup, its own INFO messages are below the initial level CL_LOG_WARNING",
            log_list->size() == 0);

      CL_LOG(CL_LOG_INFO, "info is dropped");
      CHECK(3, "an INFO message is dropped at the initial level", log_list->size() == 0);

      const int line = __LINE__ + 1;
      CL_LOG(CL_LOG_WARNING, "plain warning");
      CL_LOG_STR(CL_LOG_ERROR, "error with text", "the text");
      CL_LOG_INT(CL_LOG_WARNING, "number", 42);
      CL_LOG_STR_STR_INT(CL_LOG_WARNING, "two texts and a number", "a", nullptr, 7);
      CL_LOG_STR(CL_LOG_WARNING, "empty text", "");
      CHECK(4, "five messages at WARNING and ERROR are queued, none flushed",
            log_list->size() == 5 && flush_calls == 0);

      CHECK(6, "cl_log_list_flush() calls the flush function once and empties the list",
            cl_log_list_flush() == CL_RETVAL_OK && flush_calls == 1 && log_list->size() == 0);
      const std::vector<Message> got = take_flushed();
      const std::string module_prefix = std::string(__func__) + " [test_cl_log_list.cc/" + std::to_string(line) + "]";
      CHECK(5, "the first entry holds message, level, creator thread and \"function [file/line]\"",
            !got.empty() && got[0].message == "plain warning" && got[0].parameter.empty() &&
            got[0].type == CL_LOG_WARNING && got[0].thread_id == 0 && got[0].thread_state == CL_THREAD_CREATOR &&
            starts_with(got[0].thread_name, "application (t@") && got[0].module == module_prefix);
      CHECK(7, "the flush function gets the messages in log order",
            got.size() == 5 && got[0].message == "plain warning" && got[1].message == "error with text" &&
            got[2].message == "number" && got[3].message == "two texts and a number" &&
            got[4].message == "empty text");
      CHECK(8, "the parameters are the text, the number, \"\\\"a/nullptr/7\\\"\" and empty for an empty text",
            got.size() == 5 && got[0].parameter.empty() && got[1].parameter == "the text" && got[2].parameter == "42" &&
            got[3].parameter == "\"a/nullptr/7\"" && got[4].parameter.empty());
      CHECK(9, "the levels are kept", got.size() == 5 && got[1].type == CL_LOG_ERROR && got[2].type == CL_LOG_WARNING);
      CHECK(10, "flushing an empty list does not call the flush function",
            cl_log_list_flush() == CL_RETVAL_OK && flush_calls == 1);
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
      CHECK(15, "at CL_LOG_OFF even an ERROR message is dropped", log_list->size() == 0);

      CHECK(16, "an invalid level and a nullptr list are CL_RETVAL_PARAMS",
            cl_log_list_set_log_level(log_list, static_cast<cl_log_t>(CL_LOG_DEBUG + 1)) == CL_RETVAL_PARAMS &&
            cl_log_list_set_log_level(nullptr, CL_LOG_INFO) == CL_RETVAL_PARAMS);
      CL_LOG(CL_LOG_ERROR, "error after a refused level");
      CHECK(17, "a refused level leaves the level as it was", log_list->size() == 0);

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
      auto *thread_list = new ocs::comm::ThreadList();
      cl_thread_settings_t *settings = nullptr;
      const bool created =
              thread_list->create_thread(&settings, log_list, "1st worker", 1, worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK &&
              thread_list->create_thread(&settings, log_list, "2nd worker", 2, worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK;
      CHECK(21, "two workers start with the log list", created && settings->thread_log_list == log_list);
      for (int i = 0; i < 500 && workers_done < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(22, "both workers logged all their messages", workers_done == 2);
      CHECK(23, "the messages are queued, not flushed",
            log_list->size() == 2 * WORKER_MESSAGES && flush_calls == calls_before);
      while (cl_thread_settings_t *thread = thread_list->first()) {
         if (thread_list->delete_thread(thread) != CL_RETVAL_OK) {
            break;
         }
      }
      const bool all_shut_down = thread_list->size() == 0;
      delete thread_list;
      CHECK(24, "the workers are shut down", all_shut_down);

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
      const std::vector<Message> left = take_flushed();
      CHECK(32, "the cleanup hands what is left to the flush function",
            flush_calls == calls_before + 1 && left.size() == 1 && left[0].message == "left for the cleanup");
      CHECK(33, "without a log list a message is CL_RETVAL_LOG_NO_LOGLIST",
            cl_log_list_log(CL_LOG_ERROR, __LINE__, __func__, __FILE__, "no list", nullptr) ==
            CL_RETVAL_LOG_NO_LOGLIST);

      ocs::comm::LogList *immediate = nullptr;
      CHECK(34, "a list with CL_LOG_IMMEDIATE is set up",
            cl_log_list_setup(&immediate, "immediate", 7, CL_LOG_IMMEDIATE, capture_flush) == CL_RETVAL_OK);
      const ocs::comm::LogList *kept = immediate;
      CHECK(35, "a second setup into the set pointer is CL_RETVAL_PARAMS",
            cl_log_list_setup(&immediate, "again", 8, CL_LOG_IMMEDIATE, capture_flush) == CL_RETVAL_PARAMS &&
            immediate == kept);
      take_flushed();
      CL_LOG(CL_LOG_WARNING, "immediate 1");
      const bool flushed_at_once = immediate->size() == 0;
      CL_LOG(CL_LOG_WARNING, "immediate 2");
      std::vector<Message> got = take_flushed();
      CHECK(36, "each message is flushed when it is logged",
            flushed_at_once && immediate->size() == 0 && got.size() == 2 &&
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
      ocs::comm::LogList *concurrent = nullptr;
      const bool set_up = cl_log_list_setup(&concurrent, "concurrent", 0, CL_LOG_IMMEDIATE, capture_flush) ==
                          CL_RETVAL_OK && cl_log_list_set_log_level(concurrent, CL_LOG_DEBUG) == CL_RETVAL_OK;
      CHECK(41, "a CL_LOG_IMMEDIATE list at CL_LOG_DEBUG is set up", set_up);
      take_flushed();
      workers_done = 0;

      // at CL_LOG_DEBUG the commlib's own messages of thread setup, lookup and shutdown go into the list as well,
      // from the test thread and the workers, while other list locks are held
      auto *thread_list = new ocs::comm::ThreadList();
      cl_thread_settings_t *settings = nullptr;
      const bool created =
              thread_list->create_thread(&settings, concurrent, "1st worker", 1, worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK &&
              thread_list->create_thread(&settings, concurrent, "2nd worker", 2, worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK;
      for (int i = 0; i < 500 && workers_done < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(42, "both workers start and log all their messages", created && workers_done == 2);
      while (cl_thread_settings_t *thread = thread_list->first()) {
         if (thread_list->delete_thread(thread) != CL_RETVAL_OK) {
            break;
         }
      }
      delete thread_list;
      CHECK(43, "nothing is left queued, every message was flushed when it was logged",
            concurrent->size() == 0);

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

   // ---------------------------------------------------------------------------------------------
   // LOG-06 to LOG-08: the flush mutex

   /**
    * @brief Run a function in a thread of its own and wait for it with a deadline
    *
    * A hang, e.g. a deadlock, is reported instead of hanging the test: the thread is then left running. The
    * function must therefore only use namespace scope data, nothing of its caller's stack frame.
    *
    * @param body the function
    * @param seconds the deadline
    * @return true if the function returned within the deadline
    */
   bool
   run_with_deadline(const std::function<void()> &body, const int seconds) {
      /** @brief What the thread runs and how it reports back; leaked with the thread when the deadline passes */
      struct Run {
         std::function<void()> body;     ///< the function
         std::atomic<bool> done{false};  ///< set when it returned
      };
      auto *run = new Run{body};
      pthread_t thread;
      /*
       * Thread body: run the function and report that it returned
       * @param arg the Run
       * @return nullptr
       */
      const auto start = [](void *arg) -> void * {
         auto *r = static_cast<Run *>(arg);
         r->body();
         r->done = true;
         return nullptr;
      };
      if (pthread_create(&thread, nullptr, start, run) != 0) {
         delete run;
         return false;
      }
      for (int i = 0; i < seconds * 100 && !run->done; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (!run->done) {
         // the thread still uses run, so it is leaked together with the thread
         pthread_detach(thread);
         return false;
      }
      pthread_join(thread, nullptr);
      delete run;
      return true;
   }

   /** @brief The flush function calls of LOG-06 that ran at the same time as another one */
   std::atomic<int> overlapping_flushes{0};

   /** @brief The flush function calls of LOG-06 running right now */
   std::atomic<int> active_flushes{0};

   /**
    * @brief Flush function of LOG-06: slow, and counts calls that overlap
    *
    * Takes its time before it copies the batch, so that a second flush that is not serialised would overtake it.
    *
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   slow_capture_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      if (++active_flushes > 1) {
         ++overlapping_flushes;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(300));
      capture_flush(entries);
      --active_flushes;
      return CL_RETVAL_OK;
   }

   /** @brief How many messages each worker of LOG-06 logs and flushes */
   constexpr int ORDER_MESSAGES = 300;

   /**
    * @brief Thread body of LOG-06: log ORDER_MESSAGES numbered warnings, flushing after each, then wait to be shut
    * down
    *
    * Ends by itself after about 5 s if nobody shuts it down.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   order_worker_main(void *t_conf) {
      auto *config = static_cast<cl_thread_settings_t *>(t_conf);
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         for (int i = 0; i < ORDER_MESSAGES; ++i) {
            CL_LOG_INT(CL_LOG_WARNING, "order message", i);
            cl_log_list_flush();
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
    * @brief LOG-06: two threads log and flush the same list at the same time
    * @return nothing
    */
   void
   test_concurrent_flush_order() {
      ocs::comm::LogList *list = nullptr;
      if (cl_log_list_setup(&list, "order", 0, CL_LOG_FLUSHED, slow_capture_flush) != CL_RETVAL_OK) {
         CHECK(51, "every message is flushed exactly once", false);
         CHECK(52, "each thread's messages are written in the order they were logged", false);
         CHECK(53, "the flush function never runs twice at the same time", false);
         return;
      }
      take_flushed();
      workers_done = 0;
      overlapping_flushes = 0;

      auto *thread_list = new ocs::comm::ThreadList();
      cl_thread_settings_t *settings = nullptr;
      const bool created =
              thread_list->create_thread(&settings, list, "1st worker", 1, order_worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK &&
              thread_list->create_thread(&settings, list, "2nd worker", 2, order_worker_main, nullptr,
                                         nullptr, CL_TT_USER1) == CL_RETVAL_OK;
      for (int i = 0; i < 1000 && workers_done < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      while (cl_thread_settings_t *thread = thread_list->first()) {
         if (thread_list->delete_thread(thread) != CL_RETVAL_OK) {
            break;
         }
      }
      delete thread_list;
      cl_log_list_cleanup(&list);

      const std::vector<Message> got = take_flushed();
      std::array<int, 3> next{};
      bool in_order = true;
      for (const Message &m : got) {
         if (m.message == "order message" && m.thread_id >= 1 && m.thread_id <= 2) {
            in_order = in_order && m.parameter == std::to_string(next[m.thread_id]++);
         }
      }
      CHECK(51, "every message is flushed exactly once",
            created && workers_done == 2 && next[1] == ORDER_MESSAGES && next[2] == ORDER_MESSAGES);
      CHECK(52, "each thread's messages are written in the order they were logged", in_order);
      CHECK(53, "the flush function never runs twice at the same time", overlapping_flushes == 0);
   }

   /** @brief The batches the flush function of LOG-07 got, each as its messages */
   std::vector<std::vector<std::string>> logging_batches;

   /** @brief The results of the cl_log_list_flush() calls the flush function of LOG-07 made */
   std::vector<int> nested_flush_results;

   /** @brief How deep the flush function of LOG-07 is nested in itself right now */
   int logging_depth = 0;

   /** @brief The deepest the flush function of LOG-07 was nested in itself */
   int logging_max_depth = 0;

   /** @brief Whether both log calls of a LOG-07 run returned CL_RETVAL_OK */
   std::atomic<bool> logging_logged{false};

   /**
    * @brief Flush function of LOG-07: logs and flushes itself for every message "trigger"
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   logging_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      logging_max_depth = std::max(logging_max_depth, ++logging_depth);
      std::vector<std::string> batch;
      for (const ocs::comm::LogEntry &entry : entries) {
         batch.push_back(entry.message);
         if (entry.message == "trigger") {
            CL_LOG(CL_LOG_WARNING, "logged by the flush function");
            nested_flush_results.push_back(cl_log_list_flush());
         }
      }
      logging_batches.push_back(batch);
      --logging_depth;
      return CL_RETVAL_OK;
   }

   /**
    * @brief Whether LOG-07 saw the expected batches: the trigger alone, then the nested message before the next one
    * @return true if the batches, the nesting and the nested flush results are as expected
    */
   bool
   logging_flush_as_expected() {
      const std::vector<std::vector<std::string>> expected = {{"trigger"}, {"logged by the flush function", "after"}};
      return logging_batches == expected && logging_max_depth == 1 && nested_flush_results.size() == 1 &&
             nested_flush_results[0] == CL_RETVAL_OK;
   }

   /**
    * @brief Reset what the flush function of LOG-07 recorded
    * @return nothing
    */
   void
   reset_logging_flush() {
      logging_batches.clear();
      nested_flush_results.clear();
      logging_depth = 0;
      logging_max_depth = 0;
   }

   /**
    * @brief LOG-07: a flush function that logs and flushes itself
    * @return nothing
    */
   void
   test_flush_function_logs() {
      // a commlib thread: the creator of the list logs through its thread config
      reset_logging_flush();
      logging_logged = false;
      const bool own_done = run_with_deadline([] {
         ocs::comm::LogList *list = nullptr;
         if (cl_log_list_setup(&list, "logging", 0, CL_LOG_IMMEDIATE, logging_flush) == CL_RETVAL_OK) {
            logging_logged = CL_LOG(CL_LOG_WARNING, "trigger") == CL_RETVAL_OK &&
                             CL_LOG(CL_LOG_WARNING, "after") == CL_RETVAL_OK;
            cl_log_list_cleanup(&list);
         }
      }, 5);
      CHECK(61, "a commlib thread: the flush function logs and flushes without a deadlock",
            own_done && logging_logged);
      CHECK(62, "a commlib thread: the message it logs is written by the next flush, the flush function is not "
                "called nested", own_done && logging_flush_as_expected());

      // an application thread: logs into the global list, which takes the global log list mutex
      reset_logging_flush();
      ocs::comm::LogList *list = nullptr;
      const bool set_up = cl_log_list_setup(&list, "logging", 0, CL_LOG_IMMEDIATE, logging_flush) == CL_RETVAL_OK;
      logging_logged = false;
      const bool foreign_done = set_up && run_with_deadline([] {
         logging_logged = CL_LOG(CL_LOG_WARNING, "trigger") == CL_RETVAL_OK &&
                          CL_LOG(CL_LOG_WARNING, "after") == CL_RETVAL_OK;
      }, 5);
      CHECK(63, "an application thread: the flush function logs and flushes without a deadlock",
            foreign_done && logging_logged);
      CHECK(64, "an application thread: the message it logs is written by the next flush, the flush function is "
                "not called nested", foreign_done && logging_flush_as_expected());
      if (foreign_done) {
         cl_log_list_cleanup(&list);
      }
   }

   /** @brief Set by LOG-08 once the cleanup returned */
   std::atomic<bool> cleaned_up{false};

   /** @brief Set by LOG-08 once the list is set up */
   std::atomic<bool> racing_set_up{false};

   /** @brief Set by LOG-08 when the setup failed */
   std::atomic<bool> racing_setup_failed{false};

   /** @brief Set by LOG-08 once the racing thread queued its first message */
   std::atomic<bool> racing_started{false};

   /** @brief The messages the racing thread of LOG-08 queued */
   std::atomic<int> racing_queued{0};

   /** @brief Whether the cleanup of LOG-08 returned CL_RETVAL_OK and reset the list pointer */
   std::atomic<bool> racing_cleaned{false};

   /** @brief The most messages the racing thread of LOG-08 logs; the cleanup ends it long before */
   constexpr int RACING_MAX_MESSAGES = 1000000;

   /** @brief Flush function calls of LOG-08 that started after the cleanup returned */
   std::atomic<int> flushes_after_cleanup{0};

   /**
    * @brief Flush function of LOG-08: slow, and counts calls after the cleanup
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   cleanup_race_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      if (cleaned_up) {
         ++flushes_after_cleanup;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      capture_flush(entries);
      return CL_RETVAL_OK;
   }

   /**
    * @brief LOG-08: an application thread logs and flushes while the list is cleaned up
    * @return nothing
    */
   void
   test_flush_during_cleanup() {
      take_flushed();
      cleaned_up = false;
      flushes_after_cleanup = 0;

      racing_set_up = false;
      racing_setup_failed = false;
      racing_started = false;
      racing_queued = 0;
      racing_cleaned = false;

      // an application thread: logs into the global list until the cleanup took the list away
      std::thread racer([] {
         for (int i = 0; i < 5000 && !racing_set_up && !racing_setup_failed; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
         }
         for (int i = 0; racing_set_up && i < RACING_MAX_MESSAGES; ++i) {
            if (cl_log_list_log(CL_LOG_WARNING, __LINE__, __func__, __FILE__, "racing message",
                                std::to_string(i).c_str()) != CL_RETVAL_OK) {
               break;
            }
            ++racing_queued;
            racing_started = true;
            if (i % 4 == 0) {
               cl_log_list_flush();
               // the global log list mutex is not fair: without a pause the cleanup would wait until the end
               std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
         }
      });

      // set up and cleaned up by one thread, so that the cleanup clears the thread config the setup made
      const bool cleanup_done = run_with_deadline([] {
         ocs::comm::LogList *list = nullptr;
         if (cl_log_list_setup(&list, "racing", 0, CL_LOG_FLUSHED, cleanup_race_flush) != CL_RETVAL_OK) {
            racing_setup_failed = true;
            return;
         }
         racing_set_up = true;
         while (!racing_started) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(20));
         racing_cleaned = cl_log_list_cleanup(&list) == CL_RETVAL_OK && list == nullptr;
         cleaned_up = true;
      }, 10);
      if (cleanup_done) {
         racer.join();
      } else {
         // the racer may hang in the same flush as the cleanup: it is left behind with it
         racer.detach();
      }
      const int queued = racing_queued;
      const bool cleaned = racing_cleaned;

      const std::vector<Message> got = take_flushed();
      int next = 0;
      bool in_order = true;
      for (const Message &m : got) {
         if (m.message == "racing message") {
            in_order = in_order && m.parameter == std::to_string(next++);
         }
      }
      CHECK(71, "the cleanup returns while the other thread logs and flushes", cleanup_done && cleaned);
      CHECK(72, "every message queued before the cleanup is flushed exactly once and in order",
            queued > 0 && queued < RACING_MAX_MESSAGES && in_order && next == queued);
      if (!(queued > 0 && queued < RACING_MAX_MESSAGES && in_order && next == queued)) {
         printf("      %d queued, %d flushed, %s\n", queued, next, in_order ? "in order" : "out of order");
      }
      CHECK(73, "no flush function call starts after the cleanup returned", flushes_after_cleanup == 0);
   }

   /** @brief Set by the flush function of LOG-09 once it holds the batch with the message "block" */
   std::atomic<bool> blocking_entered{false};

   /** @brief Set by LOG-09 to let the flush function return */
   std::atomic<bool> blocking_release{false};

   /** @brief Whether every dropped message of LOG-09 returned CL_RETVAL_OK */
   std::atomic<bool> dropped_ok{false};

   /** @brief The result of the last application thread log call of LOG-09 */
   std::atomic<int> foreign_result{CL_RETVAL_OK};

   /**
    * @brief The flush function of LOG-09: captures the batch and, for the message "block", waits for the release
    *
    * It runs in a flush of the global list by an application thread, which holds the global log list mutex for the
    * whole flush. The wait ends after 10 s at the latest, so that a failed check cannot hang the test.
    *
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   blocking_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      const bool block = std::any_of(entries.begin(), entries.end(),
                                     [](const ocs::comm::LogEntry &entry) { return entry.message == "block"; });
      if (block) {
         blocking_entered = true;
         for (int i = 0; i < 1000 && !blocking_release; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
         }
      }
      return capture_flush(entries);
   }

   /**
    * @brief Log one WARNING message from a new application thread and wait for it
    * @param text the message
    * @return the result of CL_LOG in that thread
    */
   int
   log_from_application_thread(const char *text) {
      std::thread([text] { foreign_result = CL_LOG(CL_LOG_WARNING, text); }).join();
      return foreign_result;
   }

   /**
    * @brief LOG-09: an application thread checks the level of the global list without the mutex
    * @return nothing
    */
   void
   test_unlocked_level_check() {
      ocs::comm::LogList *list = nullptr;
      take_flushed();
      blocking_entered = false;
      blocking_release = false;
      if (cl_log_list_setup(&list, "unlocked", 0, CL_LOG_FLUSHED, blocking_flush) != CL_RETVAL_OK) {
         CHECK(81, "a dropped message does not wait for the global log list mutex held by a flush", false);
         CHECK(82, "the dropped messages are not queued", false);
         CHECK(83, "a level change of the global list reaches the unlocked check: dropped at CL_LOG_OFF, queued as "
                   "\"unknown\" at CL_LOG_WARNING", false);
         CHECK(84, "after the cleanup an application thread gets CL_RETVAL_LOG_NO_LOGLIST", false);
         return;
      }

      // an application thread flushes the global list and holds its mutex until the release
      std::thread flusher([] {
         CL_LOG(CL_LOG_WARNING, "block");
         cl_log_list_flush();
      });
      for (int i = 0; i < 500 && !blocking_entered; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      dropped_ok = false;
      const bool dropped_done = blocking_entered && run_with_deadline([] {
         bool ok = true;
         for (int i = 0; i < 10000; ++i) {
            ok = ok && CL_LOG(CL_LOG_INFO, "dropped") == CL_RETVAL_OK;
            ok = ok && CL_LOG_INT(CL_LOG_INFO, "dropped", i) == CL_RETVAL_OK;
         }
         dropped_ok = ok;
      }, 5);
      CHECK(81, "a dropped message does not wait for the global log list mutex held by a flush",
            dropped_done && dropped_ok);
      CHECK(82, "the dropped messages are not queued", list->size() == 0);
      blocking_release = true;
      flusher.join();
      take_flushed();

      // cost of a dropped message, for information only
      std::thread([] {
         const auto start = std::chrono::steady_clock::now();
         for (int i = 0; i < 1000000; ++i) {
            CL_LOG(CL_LOG_INFO, "dropped");
         }
         const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                                               start).count();
         printf("      a dropped message of an application thread costs %.1f ns\n", static_cast<double>(ns) / 1e6);
      }).join();

      // the unlocked level copy follows the level of the global list
      cl_log_list_set_log_level(list, CL_LOG_OFF);
      const int off_result = log_from_application_thread("at off");
      const bool off_dropped = list->size() == 0;
      cl_log_list_set_log_level(list, CL_LOG_WARNING);
      const int on_result = log_from_application_thread("at warning");
      cl_log_list_flush();
      const std::vector<Message> got = take_flushed();
      CHECK(83, "a level change of the global list reaches the unlocked check: dropped at CL_LOG_OFF, queued as "
                "\"unknown\" at CL_LOG_WARNING", off_result == CL_RETVAL_OK && off_dropped &&
                on_result == CL_RETVAL_OK && got.size() == 1 && got[0].message == "at warning" &&
                starts_with(got[0].thread_name, "unknown"));

      const bool cleaned = cl_log_list_cleanup(&list) == CL_RETVAL_OK;
      CHECK(84, "after the cleanup an application thread gets CL_RETVAL_LOG_NO_LOGLIST",
            cleaned && log_from_application_thread("after cleanup") == CL_RETVAL_LOG_NO_LOGLIST);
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
       "the cleanup hands leftovers to the flush function and unsets the creator settings; CL_LOG_IMMEDIATE "
       "flushes on every message; a thread without commlib settings logs into the global list",
       {"queue a message and clean up the list", "log without a list", "set up a list with CL_LOG_IMMEDIATE",
        "log twice, then from a foreign thread", "clean up"},
       "the cleanup succeeds and flushes the leftover, logging without a list is "
       "CL_RETVAL_LOG_NO_LOGLIST, immediate messages are flushed at once, the foreign one as \"unknown\" with id -1",
       {}, {31, 32, 33, 34, 35, 36, 37, 38, 39}, test_immediate_and_cleanup},
      {"LOG-05", "concurrent logging with immediate flushing (CS-3262)",
       "two threads and the test thread log into one CL_LOG_IMMEDIATE list at CL_LOG_DEBUG at the same time, the "
       "commlib's own messages included; each message is flushed once, each thread's in its order",
       {"set up a CL_LOG_IMMEDIATE list at CL_LOG_DEBUG", "start two workers with it, each logs 50 numbered warnings",
        "shut them down and clean up"},
       "all 100 worker messages are flushed once and in order, nothing stays queued, the list is cleaned up",
       {}, {41, 42, 43, 44, 45, 46}, test_concurrent_immediate},
      {"LOG-06", "concurrent flushes keep the log order (CS-3262)",
       "the flush mutex serialises the flushes: two threads that log and flush the same list at once get their "
       "batches written in the order the messages were logged",
       {"set up a CL_LOG_FLUSHED list with a slow flush function",
        "start two workers with it, each logs 300 numbered warnings and flushes after each",
        "shut them down and clean up"},
       "every message is written once, each worker's in order, and no two flush function calls overlap",
       {}, {51, 52, 53}, test_concurrent_flush_order},
      {"LOG-07", "a flush function that logs (CS-3262)",
       "a flush function may log and call cl_log_list_flush(): the message is queued for the next flush, nothing "
       "deadlocks on the flush mutex or the global log list mutex, and the flush function is not called nested",
       {"set up a CL_LOG_IMMEDIATE list whose flush function logs and flushes for a message \"trigger\"",
        "log \"trigger\" and \"after\" from the thread that set up the list, then from an application thread"},
       "both runs end within 5 s with the batches [trigger] and [logged by the flush function, after]",
       {}, {61, 62, 63, 64}, test_flush_function_logs},
      {"LOG-08", "flush during the cleanup (CS-3262)",
       "an application thread that logs and flushes while cl_log_list_cleanup() runs loses no message, and the "
       "flush function is not called after the cleanup returned",
       {"set up a CL_LOG_FLUSHED list with a slow flush function",
        "let an application thread log numbered warnings and flush after every fourth",
        "clean up the list meanwhile"},
       "the cleanup returns, every message queued before it is written once and in order, no flush after it",
       {}, {71, 72, 73}, test_flush_during_cleanup},
      {"LOG-09", "unlocked level check of application threads (CS-3532)",
       "an application thread drops a message below the level of the global list without system call and without "
       "the global log list mutex; the unlocked level copy follows level changes and the cleanup",
       {"set up a CL_LOG_FLUSHED list whose flush function blocks for a message \"block\"",
        "let an application thread log \"block\" and flush, so it holds the global log list mutex",
        "log 20000 INFO messages from another application thread", "release the flush",
        "log from application threads at CL_LOG_OFF, at CL_LOG_WARNING and after the cleanup"},
       "the INFO messages return within 5 s and are not queued, the level changes and the cleanup are seen",
       {}, {81, 82, 83, 84}, test_unlocked_level_check},
   });
}
