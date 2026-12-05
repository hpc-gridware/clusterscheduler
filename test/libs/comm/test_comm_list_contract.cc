/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/*
 * Module test of the result contract of the commlib lists (CS-3357): CL_RETVAL_OK means the list was
 * changed, an unlock error after a change is only logged; any other code means nothing was changed.
 *   - the list cleanups return the lock error and free nothing when the list cannot be locked; before the
 *     fix they freed the entries without the lock and then failed on the mutex;
 *   - cl::RawListLock::unlock_with_result() keeps a successful result and reports an unlock error only
 *     for a region that changed nothing;
 *   - cl_parameter_list_append_parameter() reports an added parameter as added when unlocking the list
 *     fails; before the fix it returned the unlock error for a parameter that was in the list.
 *
 * Locking fails on an error-checking mutex the test thread holds already (EDEADLK); unlocking fails on an
 * error-checking mutex nobody holds (EPERM). The test puts such a mutex in place of the list's own one.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <pthread.h>

#include "uti/sge_stdlib.h"

#include "comm/cl_application_error_list.h"
#include "comm/cl_commlib.h"
#include "comm/cl_fd_list.h"
#include "comm/cl_host_alias_list.h"
#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_parameter_list.h"
#include "comm/lists/cl_raw_list_lock.h"
#include "comm/lists/cl_string_list.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Log message of cl_parameter_list_append_parameter() while it holds the list lock */
   constexpr const char *ADD_PARAMETER_MESSAGE = "adding new parameter:";

   /** @brief The list whose mutex the log flush function replaces, set while CONTRACT-03 runs */
   cl_raw_list_t *unlock_fault_list = nullptr;

   /** @brief The original mutex of unlock_fault_list while the flush function replaced it, else nullptr */
   pthread_mutex_t *unlock_fault_saved = nullptr;

   /** @brief Error-checking mutex nobody holds, so that unlocking it fails */
   pthread_mutex_t unlock_fault_mutex;

   /**
    * @brief Initialise an error-checking mutex
    * @param mutex the mutex
    * @return true on success
    */
   bool
   init_errorcheck_mutex(pthread_mutex_t *mutex) {
      pthread_mutexattr_t attr;
      if (pthread_mutexattr_init(&attr) != 0) {
         return false;
      }
      const bool ok = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK) == 0 &&
                      pthread_mutex_init(mutex, &attr) == 0;
      pthread_mutexattr_destroy(&attr);
      return ok;
   }

   /**
    * @brief Flush function of the commlib log: drops the messages, prints errors and injects the unlock fault
    *
    * Runs inside a commlib log call and takes the log list lock itself, so nothing in here may log. When
    * cl_parameter_list_append_parameter() logs the new parameter it holds the lock of its list; the list then gets
    * a mutex nobody holds, so that the following unlock fails.
    *
    * @param list_p the log list to empty
    * @return CL_RETVAL_OK
    */
   int
   log_flush(cl_raw_list_t *list_p) {
      cl_raw_list_lock(list_p); // OCS_RAW_LOCK: the log flush function of the test, may not log
      cl_log_list_elem_t *elem;
      while ((elem = cl_log_list_get_first_elem(list_p)) != nullptr) {
         if (unlock_fault_list != nullptr && unlock_fault_saved == nullptr && elem->log_message != nullptr &&
             strcmp(elem->log_message, ADD_PARAMETER_MESSAGE) == 0) {
            unlock_fault_saved = unlock_fault_list->list_mutex;
            unlock_fault_list->list_mutex = &unlock_fault_mutex;
         }
         if (elem->log_type == CL_LOG_ERROR && elem->log_message != nullptr) {
            printf("   commlib error: %s %s\n", elem->log_message,
                   elem->log_parameter != nullptr ? elem->log_parameter : "");
         }
         cl_log_list_del_log(list_p);
      }
      cl_raw_list_unlock(list_p);
      return CL_RETVAL_OK;
   }

   /**
    * @brief Give a list its own mutex back after the flush function replaced it, and release that mutex
    *
    * The function under test locked the original mutex and unlocked the replacement, so the original is still
    * held by this thread.
    *
    * @return nothing
    */
   void
   restore_unlock_fault() {
      if (unlock_fault_list != nullptr && unlock_fault_saved != nullptr) {
         unlock_fault_list->list_mutex = unlock_fault_saved;
         pthread_mutex_unlock(unlock_fault_saved);
      }
      unlock_fault_list = nullptr;
      unlock_fault_saved = nullptr;
   }

   /** @brief A list whose mutex is replaced by one the calling thread holds, so that locking it fails */
   class HeldLockFault {
      cl_raw_list_t *list_;    ///< the list
      pthread_mutex_t *saved_; ///< the list's own mutex
      pthread_mutex_t fault_;  ///< the error-checking mutex the calling thread holds
      bool armed_{false};      ///< whether the list has the fault mutex now

   public:
      /**
       * @brief Replace the mutex of a list by a held error-checking mutex
       * @param list the list
       */
      explicit HeldLockFault(cl_raw_list_t *list) : list_(list), saved_(list->list_mutex), fault_() {
         if (init_errorcheck_mutex(&fault_) && pthread_mutex_lock(&fault_) == 0) {
            list_->list_mutex = &fault_;
            armed_ = true;
         }
      }

      HeldLockFault(const HeldLockFault &) = delete;
      HeldLockFault &operator=(const HeldLockFault &) = delete;

      /** @brief Give the list its own mutex back */
      ~HeldLockFault() {
         disarm();
      }

      /**
       * @brief Whether the fault is in place
       * @return true if locking the list fails now
       */
      [[nodiscard]] bool armed() const {
         return armed_;
      }

      /**
       * @brief Free the fault mutex without touching the list, for a list that was freed meanwhile
       * @return nothing
       */
      void forget() {
         if (armed_) {
            pthread_mutex_unlock(&fault_);
            pthread_mutex_destroy(&fault_);
            armed_ = false;
         }
      }

      /**
       * @brief Give the list its own mutex back and free the fault mutex
       * @return nothing
       */
      void disarm() {
         if (armed_) {
            list_->list_mutex = saved_;
            pthread_mutex_unlock(&fault_);
            pthread_mutex_destroy(&fault_);
            armed_ = false;
         }
      }
   };

   /**
    * @brief Run one list cleanup against a list that cannot be locked, then without the fault
    * @param first_check the id of the first of the two CHECKs
    * @param name the list, for the labels
    * @param list the list, with one entry
    * @param cleanup the cleanup function of the list
    * @return nothing; CHECK records the results
    */
   void
   cleanup_with_lock_fault(const int first_check, const char *name, cl_raw_list_t *list,
                           int (*cleanup)(cl_raw_list_t **)) {
      char text[256];
      int ret = CL_RETVAL_UNKNOWN;
      unsigned long count = 0;
      bool still_there = false;
      {
         HeldLockFault fault(list);
         if (fault.armed()) {
            cl_raw_list_t *list_p = list;
            ret = cleanup(&list_p);
            still_there = list_p == list;
            if (still_there) {
               count = cl_raw_list_get_elem_count(list);
            } else {
               fault.forget();
            }
         }
      }
      snprintf(text, sizeof(text), "CLEANUP: %s cleanup returns the lock error and keeps list and entry", name);
      CHECK(first_check, text, ret == CL_RETVAL_MUTEX_LOCK_ERROR && still_there && count == 1);
      if (ret != CL_RETVAL_MUTEX_LOCK_ERROR || !still_there || count != 1) {
         printf("      returned %s, list %s, %lu entries\n", cl_get_error_text(ret), still_there ? "kept" : "gone",
                count);
      }

      // a list the faulty cleanup freed must not be touched again
      cl_raw_list_t *list_p = list;
      ret = still_there ? cleanup(&list_p) : CL_RETVAL_UNKNOWN;
      snprintf(text, sizeof(text), "CLEANUP: %s cleanup frees the list without the fault", name);
      CHECK(first_check + 1, text, ret == CL_RETVAL_OK && list_p == nullptr);
   }

   /**
    * @brief The list cleanups free nothing when their list cannot be locked
    * @return nothing; CHECK records the results
    */
   void
   test_cleanup_lock_fault() {
      printf("\n--- CLEANUP: list cleanups when the list cannot be locked ---\n");

      cl_raw_list_t *list = nullptr;
      char string[] = "entry";
      if (cl_string_list_setup(&list, "string list") == CL_RETVAL_OK &&
          cl_string_list_append_string(list, string, 1) == CL_RETVAL_OK) {
         cleanup_with_lock_fault(1, "string list", list, cl_string_list_cleanup);
      }

      list = nullptr;
      if (cl_parameter_list_setup(&list, "parameter list") == CL_RETVAL_OK &&
          cl_parameter_list_append_parameter(list, "name", "value", 1) == CL_RETVAL_OK) {
         cleanup_with_lock_fault(3, "parameter list", list, cl_parameter_list_cleanup);
      }

      list = nullptr;
      if (cl_host_alias_list_setup(&list, "host alias list") == CL_RETVAL_OK &&
          cl_host_alias_list_append_host(list, "host-a", "alias-a", 1) == CL_RETVAL_OK) {
         cleanup_with_lock_fault(5, "host alias list", list, cl_host_alias_list_cleanup);
      }

      list = nullptr;
      if (cl_application_error_list_setup(&list, "application error list") == CL_RETVAL_OK &&
          cl_application_error_list_push_error(list, CL_LOG_ERROR, CL_RETVAL_PARAMS, "test", 1) == CL_RETVAL_OK) {
         cleanup_with_lock_fault(7, "application error list", list, cl_application_error_list_cleanup);
      }

      list = nullptr;
      auto *fd_data = reinterpret_cast<cl_com_fd_data_t *>(sge_malloc(sizeof(cl_com_fd_data_t)));
      if (fd_data != nullptr) {
         memset(fd_data, 0, sizeof(cl_com_fd_data_t));
         fd_data->fd = -1;
         if (cl_fd_list_setup(&list, "fd list") == CL_RETVAL_OK &&
             cl_fd_list_register_fd(list, fd_data, 1) == CL_RETVAL_OK) {
            cleanup_with_lock_fault(9, "fd list", list, cl_fd_list_cleanup);
         } else {
            sge_free(&fd_data);
         }
      }
   }

   /**
    * @brief unlock_with_result() keeps a successful result and reports an unlock error only otherwise
    * @return nothing; CHECK records the results
    */
   void
   test_unlock_with_result() {
      printf("\n--- RESULT: cl::RawListLock::unlock_with_result() ---\n");

      cl_raw_list_t *list = nullptr;
      if (cl_raw_list_setup(&list, "raw list", 1) != CL_RETVAL_OK) {
         CHECK(11, "RESULT: an unlock failure after a change gives CL_RETVAL_OK", false);
         CHECK(12, "RESULT: an unlock failure without a change gives the unlock error", false);
         CHECK(13, "RESULT: without a fault the result of the region is returned", false);
         return;
      }

      // the region changed the list, unlocking fails
      int results[2] = {CL_RETVAL_UNKNOWN, CL_RETVAL_UNKNOWN};
      const int region_results[2] = {CL_RETVAL_OK, CL_RETVAL_PARAMS};
      for (int i = 0; i < 2; i++) {
         cl::RawListLock lock(list);
         if (lock.ok()) {
            pthread_mutex_t *saved = list->list_mutex;
            list->list_mutex = &unlock_fault_mutex;
            results[i] = lock.unlock_with_result(region_results[i]);
            list->list_mutex = saved;
            pthread_mutex_unlock(saved);
         }
      }
      CHECK(11, "RESULT: an unlock failure after a change gives CL_RETVAL_OK", results[0] == CL_RETVAL_OK);
      CHECK(12, "RESULT: an unlock failure without a change gives the unlock error",
            results[1] == CL_RETVAL_MUTEX_UNLOCK_ERROR);

      int plain = CL_RETVAL_UNKNOWN;
      {
         cl::RawListLock lock(list);
         if (lock.ok()) {
            plain = lock.unlock_with_result(CL_RETVAL_PARAMS);
         }
      }
      CHECK(13, "RESULT: without a fault the result of the region is returned", plain == CL_RETVAL_PARAMS);
      cl_raw_list_cleanup(&list);
   }

   /**
    * @brief An added parameter is reported as added when unlocking the list fails
    * @return nothing; CHECK records the results
    */
   void
   test_append_unlock_fault() {
      printf("\n--- APPEND: parameter list append when unlocking fails ---\n");

      cl_raw_list_t *list = nullptr;
      if (cl_parameter_list_setup(&list, "parameter list") != CL_RETVAL_OK) {
         CHECK(21, "APPEND: the append reports CL_RETVAL_OK", false);
         CHECK(22, "APPEND: the unlock fault was injected", false);
         CHECK(23, "APPEND: the parameter is in the list", false);
         return;
      }

      unlock_fault_list = list;
      const int ret = cl_parameter_list_append_parameter(list, "name", "value", 1);
      const bool injected = unlock_fault_saved != nullptr;
      restore_unlock_fault();

      CHECK(21, "APPEND: the append reports CL_RETVAL_OK", ret == CL_RETVAL_OK);
      if (ret != CL_RETVAL_OK) {
         printf("      returned %s\n", cl_get_error_text(ret));
      }
      CHECK(22, "APPEND: the unlock fault was injected", injected);

      char *param_string = nullptr;
      const bool present = cl_parameter_list_get_param_string(list, &param_string, 1) == CL_RETVAL_OK &&
                           param_string != nullptr && strcmp(param_string, "name=value") == 0;
      CHECK(23, "APPEND: the parameter is in the list", present);
      sge_free(&param_string);
      cl_parameter_list_cleanup(&list);
   }

} // namespace

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   if (!init_errorcheck_mutex(&unlock_fault_mutex)) {
      printf("cannot initialise an error-checking mutex\n");
      return 1;
   }
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, log_flush) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }

   const int ret = ocs::module_test::run(argc, argv, {
      {"CONTRACT-01", "list cleanups when the list cannot be locked (CS-3357)",
       "the cleanups of the string, parameter, host alias, application error and fd list return the lock "
       "error and free nothing when their list cannot be locked",
       {"set up each list with one entry",
        "replace the list's mutex by an error-checking mutex the test thread holds and clean up",
        "give the list its mutex back and clean up again"},
       "the first cleanup returns CL_RETVAL_MUTEX_LOCK_ERROR and leaves list and entry; the second frees the list",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, test_cleanup_lock_fault},
      {"CONTRACT-02", "unlock_with_result() (CS-3357)",
       "cl::RawListLock::unlock_with_result() keeps CL_RETVAL_OK when unlocking fails and returns the unlock "
       "error for any other result",
       {"lock a list, replace its mutex by one nobody holds and unlock with CL_RETVAL_OK, then with "
        "CL_RETVAL_PARAMS",
        "lock and unlock with CL_RETVAL_PARAMS without a fault"},
       "CL_RETVAL_OK, CL_RETVAL_MUTEX_UNLOCK_ERROR and CL_RETVAL_PARAMS",
       {}, {11, 12, 13}, test_unlock_with_result},
      {"CONTRACT-03", "parameter append when unlocking fails (CS-3357)",
       "cl_parameter_list_append_parameter() reports a parameter it added as added when unlocking the list fails",
       {"let the log flush function replace the list's mutex by one nobody holds while the append holds the "
        "lock",
        "append a parameter", "give the list its mutex back and read the parameters"},
       "the append returns CL_RETVAL_OK and the parameter is in the list",
       {}, {21, 22, 23}, test_append_unlock_fault},
   });

   cl_com_cleanup_commlib();
   pthread_mutex_destroy(&unlock_fault_mutex);
   return ret;
}
