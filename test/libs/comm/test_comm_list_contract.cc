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
 *   - the list cleanups returned the lock error and freed nothing when the list could not be locked; that
 *     scenario (CONTRACT-01) went with the last of those lists, the fd list, which is an ocs::comm::FdList with
 *     a std::mutex since CS-3262 step 8h;
 *   - cl::RawListLock::unlock_with_result() keeps a successful result and reports an unlock error only
 *     for a region that changed nothing;
 *   - cl_parameter_list_append_parameter() reported an added parameter as added when unlocking the list
 *     failed; that scenario (CONTRACT-03) went with the list itself, which is an ocs::comm::ParameterList
 *     without a lock of its own since CS-3262 step 8c.
 *
 * Unlocking fails on an error-checking mutex nobody holds (EPERM). The test puts such a mutex in place of the
 * list's own one.
 */

#include <cstdio>
#include <vector>

#include <pthread.h>

#include "comm/cl_commlib.h"
#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_raw_list_lock.h"

#include "ocs_module_test.h"

namespace {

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
    * @brief Flush function of the commlib log: drops the messages and prints errors
    *
    * Runs inside a commlib log call, without the log list lock.
    *
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   log_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      for (const ocs::comm::LogEntry &entry : entries) {
         if (entry.type == CL_LOG_ERROR && !entry.message.empty()) {
            printf("   commlib error: %s %s\n", entry.message.c_str(), entry.parameter.c_str());
         }
      }
      return CL_RETVAL_OK;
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
      {"CONTRACT-02", "unlock_with_result() (CS-3357)",
       "cl::RawListLock::unlock_with_result() keeps CL_RETVAL_OK when unlocking fails and returns the unlock "
       "error for any other result",
       {"lock a list, replace its mutex by one nobody holds and unlock with CL_RETVAL_OK, then with "
        "CL_RETVAL_PARAMS",
        "lock and unlock with CL_RETVAL_PARAMS without a fault"},
       "CL_RETVAL_OK, CL_RETVAL_MUTEX_UNLOCK_ERROR and CL_RETVAL_PARAMS",
       {}, {11, 12, 13}, test_unlock_with_result},
   });

   cl_com_cleanup_commlib();
   pthread_mutex_destroy(&unlock_fault_mutex);
   return ret;
}
