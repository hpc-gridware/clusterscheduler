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
 * Module test of the endpoint list of the commlib (CS-3347):
 *
 * cl_endpoint_list_define_endpoint() looked the endpoint up, unlocked the list, built the new element and
 * locked the list again to append it. Two threads defining the same endpoint could both miss it and both
 * append it: the list held the endpoint twice, and sge_htable_store() replaced the hash entry of the first
 * element silently (EPLIST-01). When the second lock failed, the new element and its copy of the endpoint
 * leaked (EPLIST-02, visible under valgrind or LeakSanitizer). The function also returned the unlock error
 * after it had defined the endpoint (EPLIST-03), and cl_endpoint_list_undefine_endpoint() returned it after it
 * had removed the endpoint (EPLIST-04), so that a caller could not tell whether the list was changed.
 *
 * The tests need no seam in the library: the test binary defines gettimeofday() (ocs_test_time_hook.h), which
 * the define function called after the lookup, while the list was unlocked (with the fix it reads the clock
 * before it locks the list, so the second definition of EPLIST-01 runs first and the first one finds its entry);
 * and the list's hash table is replaced
 * by one whose hash function replaces the list's mutex by an error-checking mutex nobody holds, so that the next
 * unlock fails with EPERM.
 *
 * cl_endpoint_list_cleanup() did not check whether it locked the list and freed the entries anyway (EPLIST-05:
 * the list's mutex is replaced by an error-checking mutex the test thread holds, so that locking fails with
 * EDEADLK). cl_com_create_endpoint() documents that the address may be nullptr, and dereferenced it (EPLIST-06).
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_endpoint_list.h"
#include "comm/lists/cl_log_list.h"
#include "uti/sge_htable.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"
#include "ocs_test_time_hook.h"

/** @brief Log message of cl_endpoint_list_define_endpoint() when unlocking fails after the define (CS-3347) */
static const char *const DEFINE_UNLOCK_ERROR_MESSAGE = "defined endpoint, but could not unlock the endpoint list";

/** @brief Log message of cl_endpoint_list_undefine_endpoint() when unlocking fails after the removal (CS-3347) */
static const char *const UNDEFINE_UNLOCK_ERROR_MESSAGE =
        "undefined endpoint, but could not unlock the endpoint list";

/** @brief Whether the unlock error of cl_endpoint_list_define_endpoint() was logged */
static bool define_unlock_error_logged = false;

/** @brief Whether the unlock error of cl_endpoint_list_undefine_endpoint() was logged */
static bool undefine_unlock_error_logged = false;

/** @brief The endpoint list the second definition goes to, set while EPLIST-01 runs */
static cl_raw_list_t *race_list = nullptr;

/** @brief The endpoint the second definition defines, set while EPLIST-01 runs */
static cl_com_endpoint_t *race_endpoint = nullptr;

/** @brief Result of the second definition of EPLIST-01 */
static int race_result = CL_RETVAL_UNKNOWN;

/** @brief Guards race_done */
static pthread_mutex_t race_mutex = PTHREAD_MUTEX_INITIALIZER;

/** @brief Signals race_done */
static pthread_cond_t race_cond = PTHREAD_COND_INITIALIZER;

/** @brief Whether the second definition of EPLIST-01 returned */
static bool race_done = false;

/** @brief Whether the second definition of EPLIST-01 returned while the first one waited for it */
static bool race_done_in_time = false;

/** @brief The thread of the second definition of EPLIST-01 */
static pthread_t race_thread{};

/** @brief Whether race_thread was started */
static bool race_thread_started = false;

/** @brief The list whose mutex a fault replaces, set while EPLIST-02 to EPLIST-04 run */
static cl_raw_list_t *fault_list = nullptr;

/** @brief The original mutex of fault_list while a fault replaced it, else nullptr */
static pthread_mutex_t *fault_saved = nullptr;

/** @brief Error-checking mutex; held by the test thread in EPLIST-02, held by nobody in EPLIST-03 and EPLIST-04 */
static pthread_mutex_t fault_mutex;

/** @brief Flush function of the commlib log: prints errors, notes the unlock errors and drops the messages
 *
 * Called while the commlib holds its log mutex, so nothing in here may log.
 *
 * @param list_p the log list to empty
 * @return CL_RETVAL_OK
 */
static int
ocs_test_log_flush(cl_raw_list_t *list_p) {
   cl_raw_list_lock(list_p);
   cl_log_list_elem_t *elem;
   while ((elem = cl_log_list_get_first_elem(list_p)) != nullptr) {
      if (elem->log_message != nullptr) {
         if (strcmp(elem->log_message, DEFINE_UNLOCK_ERROR_MESSAGE) == 0) {
            define_unlock_error_logged = true;
         } else if (strcmp(elem->log_message, UNDEFINE_UNLOCK_ERROR_MESSAGE) == 0) {
            undefine_unlock_error_logged = true;
         }
         if (elem->log_type == CL_LOG_ERROR) {
            printf("   commlib error: %s %s\n", elem->log_message,
                   elem->log_parameter != nullptr ? elem->log_parameter : "");
         }
      }
      cl_log_list_del_log(list_p);
   }
   cl_raw_list_unlock(list_p);
   return CL_RETVAL_OK;
}

/** @brief Initialise an error-checking mutex
 * @param mutex the mutex
 * @return true on success
 */
static bool
ocs_test_init_errorcheck_mutex(pthread_mutex_t *mutex) {
   pthread_mutexattr_t attr;
   if (pthread_mutexattr_init(&attr) != 0) {
      return false;
   }
   const bool ok = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK) == 0 &&
                   pthread_mutex_init(mutex, &attr) == 0;
   pthread_mutexattr_destroy(&attr);
   return ok;
}

/** @brief Replace the mutex of fault_list by fault_mutex, once
 * @return nothing
 */
static void
ocs_test_replace_mutex() {
   if (fault_list != nullptr && fault_saved == nullptr) {
      fault_saved = fault_list->list_mutex;
      fault_list->list_mutex = &fault_mutex;
   }
}

/** @brief Give fault_list its own mutex back
 * @param unlock_saved unlock the own mutex too, which a failed unlock of the replacing mutex left locked
 * @return whether the mutex had been replaced
 */
static bool
ocs_test_restore_mutex(const bool unlock_saved) {
   pthread_mutex_t *saved = fault_saved;
   if (fault_list != nullptr && saved != nullptr) {
      fault_list->list_mutex = saved;
      if (unlock_saved) {
         pthread_mutex_unlock(saved);
      }
   }
   fault_list = nullptr;
   fault_saved = nullptr;
   return saved != nullptr;
}

/** @brief Hash function of the hash tables of EPLIST-03 and EPLIST-04: replaces the list's mutex, then hashes
 *
 * The define and undefine functions call it in their lookup, while they hold the list lock, so the next unlock
 * goes to a mutex nobody holds and fails: in a definition the unlock after the lookup, if there is one, or the
 * unlock at the end. It replaces the mutex only while fault_list is set.
 *
 * @param key the key, a string
 * @return the hash value
 */
static int
ocs_test_replace_mutex_and_hash(const void *key) {
   ocs_test_replace_mutex();
   return hash_func_string(key);
}

/** @brief Give an endpoint list a hash table whose hash function replaces the list's mutex
 * @param list the endpoint list, empty
 * @return true on success
 */
static bool
ocs_test_replace_hash_table(cl_raw_list_t *list) {
   auto *ldata = static_cast<cl_endpoint_list_data_t *>(list->list_data);
   if (ldata->ht != nullptr) {
      sge_htable_destroy(ldata->ht);
   }
   ldata->ht = sge_htable_create(4, dup_func_string, ocs_htable_release_string, ocs_test_replace_mutex_and_hash,
                                 hash_compare_string);
   return ldata->ht != nullptr;
}

/** @brief Count the elements of an endpoint list that hold an endpoint
 * @param list the endpoint list
 * @param endpoint the endpoint
 * @return the number of elements
 */
static int
ocs_test_count_endpoint(cl_raw_list_t *list, cl_com_endpoint_t *endpoint) {
   int count = 0;
   cl_raw_list_lock(list);
   for (cl_endpoint_list_elem_t *elem = cl_endpoint_list_get_first_elem(list); elem != nullptr;
        elem = cl_endpoint_list_get_next_elem(elem)) {
      if (cl_com_compare_endpoints(elem->endpoint, endpoint) == 1) {
         count++;
      }
   }
   cl_raw_list_unlock(list);
   return count;
}

/** @brief Tell whether the hash table of an endpoint list finds an endpoint, and in which element
 * @param list the endpoint list
 * @param endpoint the endpoint
 * @return the element the hash table holds for the endpoint, or nullptr
 */
static const cl_endpoint_list_elem_t *
ocs_test_hashed_elem(cl_raw_list_t *list, const cl_com_endpoint_t *endpoint) {
   const auto *ldata = static_cast<cl_endpoint_list_data_t *>(list->list_data);
   const void *found = nullptr;
   if (ldata->ht == nullptr || sge_htable_lookup(ldata->ht, endpoint->hash_id, &found) != True) {
      return nullptr;
   }
   return static_cast<const cl_endpoint_list_elem_t *>(found);
}

/** @brief Thread of EPLIST-01: defines race_endpoint in race_list and tells the waiting thread
 * @param arg unused
 * @return nullptr
 */
static void *
ocs_test_race_thread([[maybe_unused]] void *arg) {
   const int ret = cl_endpoint_list_define_endpoint(race_list, race_endpoint, 2, CL_CM_AC_DISABLED, false);
   pthread_mutex_lock(&race_mutex);
   race_result = ret;
   race_done = true;
   pthread_cond_signal(&race_cond);
   pthread_mutex_unlock(&race_mutex);
   return nullptr;
}

/** @brief Time hook action of EPLIST-01: starts the second definition and waits up to 5 seconds for it
 *
 * Without the fix the first definition runs it after its lookup, with the list unlocked, so the second
 * definition misses the endpoint as well and appends it. A definition that held the list lock here would make
 * the second one wait for the lock; the timeout then lets the first one go on.
 *
 * @return nothing
 */
static void
ocs_test_start_race() {
   race_done = false;
   race_done_in_time = false;
   race_thread_started = pthread_create(&race_thread, nullptr, ocs_test_race_thread, nullptr) == 0;
   if (!race_thread_started) {
      return;
   }
   struct timespec deadline{};
   clock_gettime(CLOCK_REALTIME, &deadline);
   deadline.tv_sec += 5;
   pthread_mutex_lock(&race_mutex);
   while (!race_done) {
      if (pthread_cond_timedwait(&race_cond, &race_mutex, &deadline) != 0) {
         break;
      }
   }
   race_done_in_time = race_done;
   pthread_mutex_unlock(&race_mutex);
}

/** @brief Time hook action of EPLIST-02: replaces the list's mutex by fault_mutex, which this thread holds
 *
 * Locking the list afterwards fails with EDEADLK.
 *
 * @return nothing
 */
static void
ocs_test_lock_fault() {
   if (pthread_mutex_lock(&fault_mutex) == 0) {
      ocs_test_replace_mutex();
   }
}

/** @brief Create a test endpoint on the loopback address
 * @param name the component name
 * @param id the component id
 * @return the endpoint, which the caller frees, or nullptr
 */
static cl_com_endpoint_t *
ocs_test_create_endpoint(const char *name, const unsigned long id) {
   struct in_addr in_addr{};
   in_addr.s_addr = htonl(INADDR_LOOPBACK);
   return cl_com_create_endpoint("localhost", name, id, &in_addr);
}

/**
 * @brief Two threads define the same endpoint at once: it is in the list once
 * @return nothing; CHECK records the results
 */
static void
test_define_race() {
   printf("\n--- EPLIST: two threads define the same endpoint ---\n");

   cl_raw_list_t *list = nullptr;
   cl_com_endpoint_t *endpoint = ocs_test_create_endpoint("execd", 1);
   const bool prepared = cl_endpoint_list_setup(&list, "test endpoint list", 0, 0, true) == CL_RETVAL_OK &&
                         endpoint != nullptr;
   CHECK(1, "EPLIST: an endpoint list with a hash table and an endpoint are prepared", prepared);

   if (prepared) {
      race_list = list;
      race_endpoint = endpoint;
      race_result = CL_RETVAL_UNKNOWN;
      ocs::test::arm_time_hook(ocs_test_start_race);
      const int ret = cl_endpoint_list_define_endpoint(list, endpoint, 1, CL_CM_AC_DISABLED, false);
      ocs::test::disarm_time_hook();
      if (race_thread_started) {
         pthread_join(race_thread, nullptr);
         race_thread_started = false;
      }

      const int count = ocs_test_count_endpoint(list, endpoint);
      const cl_endpoint_list_elem_t *hashed = ocs_test_hashed_elem(list, endpoint);
      printf("   first definition: %s, second definition: %s (%s), elements for the endpoint: %d\n",
             cl_get_error_text(ret), cl_get_error_text(race_result),
             race_done_in_time ? "while the first one waited" : "after the first one", count);

      CHECK(2, "EPLIST: the second definition ran while the first one was defining the endpoint",
            ocs::test::time_hook_fired.load());
      CHECK(3, "EPLIST: both definitions return CL_RETVAL_OK", ret == CL_RETVAL_OK && race_result == CL_RETVAL_OK);
      CHECK(4, "EPLIST: the list holds the endpoint once", count == 1);
      CHECK(5, "EPLIST: the hash table finds the element of the list",
            hashed != nullptr && hashed == cl_endpoint_list_get_first_elem(list));
      CHECK(6, "EPLIST: the list holds nothing else", cl_raw_list_get_elem_count(list) == 1);
   }

   race_list = nullptr;
   race_endpoint = nullptr;
   cl_com_free_endpoint(&endpoint);
   if (list != nullptr) {
      cl_endpoint_list_cleanup(&list);
   }
}

/**
 * @brief Locking the list fails while an endpoint is defined: nothing changes, nothing is lost
 * @return nothing; CHECK records the results
 */
static void
test_define_lock_fails() {
   printf("\n--- EPLIST: locking the endpoint list fails while an endpoint is defined ---\n");

   cl_raw_list_t *list = nullptr;
   cl_com_endpoint_t *endpoint = ocs_test_create_endpoint("execd", 2);
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&fault_mutex);
   const bool prepared = cl_endpoint_list_setup(&list, "test endpoint list", 0, 0, true) == CL_RETVAL_OK &&
                         endpoint != nullptr && mutex_initialized;
   CHECK(11, "EPLIST: an endpoint list, an endpoint and an error-checking mutex are prepared", prepared);

   if (prepared) {
      fault_list = list;
      fault_saved = nullptr;
      ocs::test::arm_time_hook(ocs_test_lock_fault);
      const int ret = cl_endpoint_list_define_endpoint(list, endpoint, 1, CL_CM_AC_DISABLED, false);
      ocs::test::disarm_time_hook();
      const bool replaced = ocs_test_restore_mutex(false);
      if (replaced) {
         pthread_mutex_unlock(&fault_mutex);
      }

      printf("   cl_endpoint_list_define_endpoint() returned %s\n", cl_get_error_text(ret));
      CHECK(12, "EPLIST: the mutex of the list was replaced during the definition", replaced);
      CHECK(13, "EPLIST: the definition returns the lock error", ret == CL_RETVAL_MUTEX_LOCK_ERROR);
      CHECK(14, "EPLIST: the list is unchanged", cl_raw_list_get_elem_count(list) == 0 &&
                                                ocs_test_hashed_elem(list, endpoint) == nullptr);
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&fault_mutex);
   }
   cl_com_free_endpoint(&endpoint);
   if (list != nullptr) {
      cl_endpoint_list_cleanup(&list);
   }
}

/**
 * @brief Cleaning up an endpoint list that cannot be locked frees nothing
 * @return nothing; CHECK records the results
 */
static void
test_cleanup_lock_fails() {
   printf("\n--- EPLIST: locking the endpoint list fails while it is cleaned up ---\n");

   cl_raw_list_t *list = nullptr;
   cl_com_endpoint_t *endpoint = ocs_test_create_endpoint("execd", 5);
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&fault_mutex);
   const bool prepared = cl_endpoint_list_setup(&list, "test endpoint list", 0, 0, true) == CL_RETVAL_OK &&
                         endpoint != nullptr && mutex_initialized &&
                         cl_endpoint_list_define_endpoint(list, endpoint, 1, CL_CM_AC_DISABLED, false) == CL_RETVAL_OK;
   CHECK(41, "EPLIST: an endpoint list holding an endpoint and an error-checking mutex are prepared", prepared);

   if (prepared) {
      pthread_mutex_lock(&fault_mutex);
      fault_list = list;
      fault_saved = nullptr;
      ocs_test_replace_mutex();
      cl_raw_list_t *cleaned = list;
      const int ret = cl_endpoint_list_cleanup(&cleaned);
      ocs_test_restore_mutex(false);
      pthread_mutex_unlock(&fault_mutex);

      printf("   cl_endpoint_list_cleanup() returned %s\n", cl_get_error_text(ret));
      CHECK(42, "EPLIST: the cleanup returns the lock error", ret == CL_RETVAL_MUTEX_LOCK_ERROR);
      CHECK(43, "EPLIST: the list is left as it was", cleaned == list && list->list_data != nullptr &&
                                                      ocs_test_count_endpoint(list, endpoint) == 1 &&
                                                      ocs_test_hashed_elem(list, endpoint) != nullptr);
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&fault_mutex);
   }
   cl_com_free_endpoint(&endpoint);
   if (list != nullptr) {
      cl_endpoint_list_cleanup(&list);
   }
}

/**
 * @brief An endpoint can be created without an address
 * @return nothing; CHECK records the results
 */
static void
test_create_endpoint_without_address() {
   printf("\n--- EPLIST: an endpoint without an address ---\n");

   cl_com_endpoint_t *endpoint = cl_com_create_endpoint("localhost", "execd", 6, nullptr);
   CHECK(51, "EPLIST: the endpoint is created", endpoint != nullptr);
   CHECK(52, "EPLIST: its address is 0 and its other parts are taken over",
         endpoint != nullptr && endpoint->addr.s_addr == 0 && strcmp(endpoint->comp_host, "localhost") == 0 &&
         strcmp(endpoint->comp_name, "execd") == 0 && endpoint->comp_id == 6 && endpoint->hash_id != nullptr);
   cl_com_free_endpoint(&endpoint);
}

/**
 * @brief The list lock is held from the lookup to the append, and an unlock error after the define is no error
 * @return nothing; CHECK records the results
 */
static void
test_define_unlock_fails() {
   printf("\n--- EPLIST: unlocking the endpoint list fails after the lookup of a definition ---\n");

   cl_raw_list_t *list = nullptr;
   cl_com_endpoint_t *endpoint = ocs_test_create_endpoint("execd", 3);
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&fault_mutex);
   const bool prepared = cl_endpoint_list_setup(&list, "test endpoint list", 0, 0, true) == CL_RETVAL_OK &&
                         endpoint != nullptr && mutex_initialized &&
                         ocs_test_replace_hash_table(list);
   CHECK(21, "EPLIST: an endpoint list with a mutex replacing hash table and an endpoint are prepared", prepared);

   if (prepared) {
      fault_list = list;
      fault_saved = nullptr;
      define_unlock_error_logged = false;
      const int ret = cl_endpoint_list_define_endpoint(list, endpoint, 1, CL_CM_AC_DISABLED, false);
      // the failed unlock left the list's own mutex locked
      const bool replaced = ocs_test_restore_mutex(true);

      const int count = ocs_test_count_endpoint(list, endpoint);
      printf("   cl_endpoint_list_define_endpoint() returned %s, elements for the endpoint: %d\n",
             cl_get_error_text(ret), count);
      CHECK(22, "EPLIST: the mutex of the list was replaced in the lookup", replaced);
      CHECK(23, "EPLIST: the endpoint was appended under the lock of the lookup and is in list and hash table",
            count == 1 && ocs_test_hashed_elem(list, endpoint) == cl_endpoint_list_get_first_elem(list));
      CHECK(24, "EPLIST: the definition returns CL_RETVAL_OK, the endpoint is defined", ret == CL_RETVAL_OK);
      CHECK(25, "EPLIST: the failed unlock is logged", define_unlock_error_logged);
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&fault_mutex);
   }
   cl_com_free_endpoint(&endpoint);
   if (list != nullptr) {
      cl_endpoint_list_cleanup(&list);
   }
}

/**
 * @brief An unlock error after an endpoint was removed is no error
 * @return nothing; CHECK records the results
 */
static void
test_undefine_unlock_fails() {
   printf("\n--- EPLIST: unlocking the endpoint list fails after an endpoint was removed ---\n");

   cl_raw_list_t *list = nullptr;
   cl_com_endpoint_t *endpoint = ocs_test_create_endpoint("execd", 4);
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&fault_mutex);
   const bool prepared = cl_endpoint_list_setup(&list, "test endpoint list", 0, 0, true) == CL_RETVAL_OK &&
                         endpoint != nullptr && mutex_initialized &&
                         ocs_test_replace_hash_table(list) &&
                         cl_endpoint_list_define_endpoint(list, endpoint, 1, CL_CM_AC_DISABLED, false) ==
                         CL_RETVAL_OK;
   CHECK(31, "EPLIST: an endpoint list with a mutex replacing hash table holds an endpoint", prepared);

   if (prepared) {
      fault_list = list;
      fault_saved = nullptr;
      undefine_unlock_error_logged = false;
      const int ret = cl_endpoint_list_undefine_endpoint(list, endpoint);
      // the failed unlock left the list's own mutex locked
      const bool replaced = ocs_test_restore_mutex(true);

      printf("   cl_endpoint_list_undefine_endpoint() returned %s\n", cl_get_error_text(ret));
      CHECK(32, "EPLIST: the mutex of the list was replaced while the list was locked", replaced);
      CHECK(33, "EPLIST: the endpoint is neither in the list nor in the hash table",
            cl_raw_list_get_elem_count(list) == 0 && ocs_test_hashed_elem(list, endpoint) == nullptr);
      CHECK(34, "EPLIST: the removal returns CL_RETVAL_OK, the endpoint is removed", ret == CL_RETVAL_OK);
      CHECK(35, "EPLIST: the failed unlock is logged", undefine_unlock_error_logged);
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&fault_mutex);
   }
   cl_com_free_endpoint(&endpoint);
   if (list != nullptr) {
      cl_endpoint_list_cleanup(&list);
   }
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, ocs_test_log_flush) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }

   int ret = ocs::module_test::run(argc, argv, {
      {"EPLIST-01", "two threads define the same endpoint at once (CS-3347)",
       "cl_endpoint_list_define_endpoint() looks the endpoint up and appends it under one list lock, so that a "
       "second definition of the endpoint finds it instead of appending it a second time",
       {"create an endpoint list with a hash table",
        "define an endpoint; when the definition reads the clock, define the same endpoint in a second thread and "
        "wait up to 5 seconds for it"},
       "both definitions return CL_RETVAL_OK, the list holds the endpoint once and the hash table finds that element",
       {}, {1, 2, 3, 4, 5, 6}, test_define_race},
      {"EPLIST-02", "locking the endpoint list fails while an endpoint is defined (CS-3347)",
       "cl_endpoint_list_define_endpoint() returns the lock error and changes nothing when it cannot lock the list, "
       "and frees what it allocated",
       {"create an endpoint list",
        "define an endpoint; when the definition reads the clock, replace the list's mutex by an error-checking "
        "mutex the test thread holds"},
       "the definition returns CL_RETVAL_MUTEX_LOCK_ERROR and the list is empty; under valgrind or LeakSanitizer "
       "nothing is lost",
       {}, {11, 12, 13, 14}, test_define_lock_fails},
      {"EPLIST-03", "unlocking the endpoint list fails after the lookup of a definition (CS-3347)",
       "cl_endpoint_list_define_endpoint() holds the list lock from the lookup to the append, and returns "
       "CL_RETVAL_OK and logs the error when unlocking the list fails after the endpoint was defined",
       {"create an endpoint list whose hash function replaces the list's mutex by an error-checking mutex nobody "
        "holds", "define an endpoint"},
       "the definition returns CL_RETVAL_OK, logs the unlock error, and the endpoint is in list and hash table",
       {}, {21, 22, 23, 24, 25}, test_define_unlock_fails},
      {"EPLIST-04", "unlocking the endpoint list fails after an endpoint was removed (CS-3347)",
       "cl_endpoint_list_undefine_endpoint() returns CL_RETVAL_OK and logs the error when unlocking the list fails "
       "after the endpoint was taken out of list and hash table",
       {"create an endpoint list whose hash function replaces the list's mutex by an error-checking mutex nobody "
        "holds, and define an endpoint", "remove the endpoint"},
       "the removal returns CL_RETVAL_OK, logs the unlock error, and the endpoint is neither in list nor hash table",
       {}, {31, 32, 33, 34, 35}, test_undefine_unlock_fails},
      {"EPLIST-05", "locking the endpoint list fails while it is cleaned up (CS-3347)",
       "cl_endpoint_list_cleanup() returns the lock error and frees nothing when it cannot lock the list",
       {"create an endpoint list and define an endpoint",
        "replace the list's mutex by an error-checking mutex the test thread holds", "clean the list up"},
       "the cleanup returns CL_RETVAL_MUTEX_LOCK_ERROR; the list, its endpoint and its hash table are kept",
       {}, {41, 42, 43}, test_cleanup_lock_fails},
      {"EPLIST-06", "an endpoint without an address (CS-3347)",
       "cl_com_create_endpoint() accepts nullptr for the address, as documented, and gives the endpoint the address 0",
       {"create an endpoint without an address"},
       "the endpoint is created with the address 0 and the given host, name and id",
       {}, {51, 52}, test_create_endpoint_without_address},
   });

   cl_com_cleanup_commlib();
   return ret;
}
