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
 * Module test of the host name cache of the commlib (CS-3272):
 *   - cl_com_host_list_forget_host() removes the entries a host left in the cache, those of its
 *     name and those of its address, and nothing else;
 *   - cl_com_set_host_list_times() takes over times which fit together and keeps the current
 *     ones otherwise, and an environment variable of the daemon takes precedence.
 *
 * The entries are put into the cache directly, so that no name service is involved.
 *
 * CS-3347: cl_com_cached_gethostbyname() looks a name up in the cache, unlocks the cache to resolve the name and
 * locks it again to add the result. Two threads resolving the same name could both miss it and both add it: the
 * cache held the name twice, and the hash entry of the first one was replaced silently (since CS-3262 the name
 * index of ocs::comm::HostList). HCACHE-04 puts a second resolution of "localhost" into that gap: the commlib log
 * goes to a flush function of the test, which arms a hook in gettimeofday() (ocs_test_time_hook.h) when the first
 * resolution logs that the name is not in the cache; the first resolution reads the clock after it resolved the
 * name, and the hook resolves the name in a second thread there.
 *
 * CS-3347: cl_com_host_list_refresh() unlocks the cache while it resolves a copy of the expired entries, and
 * replaced all entries of the cache by those of the copy when it locked it again: an entry another thread added in
 * the meantime was lost. HCACHE-05 adds an entry in that gap, from the log flush function, when the refresh logs
 * that it resolves an entry of its copy; adding an entry does not log, so it can run there.
 *
 * CS-3347: cl_com_cached_gethostbyaddr() resolves the name an address resolves to back and refuses the address
 * when the two names differ. It returned the error with the copy of the resolver result still set, which the
 * caller does not free on an error. HCACHE-06 puts an entry for the name the host's address resolves to into the
 * cache, which resolves it to another name.
 */

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <strings.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <pthread.h>

#include "uti/sge_hostname.h"
#include "uti/sge_stdlib.h"

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_HostList.h"
#include "comm/lists/cl_log_list.h"

#include "ocs_module_test.h"
#include "ocs_test_time_hook.h"

/** @brief Put an entry into the host name cache of the commlib
 *
 * @param unresolved_name the name the entry was looked up by, nullptr for an address entry
 * @param resolved_name   the name the lookup returned
 * @param address         the address in dotted notation
 * @param he              the resolver result the entry holds a copy of, nullptr for none
 * @return true if the entry was added
 */
static bool
add_entry(const char *unresolved_name, const char *resolved_name, const char *address,
          struct hostent *he = nullptr) {
   auto *spec = new cl_com_host_spec_t{};
   spec->unresolved_name = unresolved_name != nullptr ? unresolved_name : "";
   spec->resolved_name = resolved_name;
   struct in_addr in{};
   if (inet_pton(AF_INET, address, &in) != 1) {
      cl_com_free_hostspec(&spec);
      return false;
   }
   spec->address = in;
   if (he != nullptr) {
      spec->hostent = ocs_commlib_hostent_value(*he);
   }
   spec->resolve_error = CL_RETVAL_OK;
   spec->creation_time = time(nullptr);
   spec->last_resolve_time = spec->creation_time;
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   list->append(lock, ocs::comm::HostSpecPtr(spec));
   return true;
}

/** @brief Count the entries of the host name cache
 * @return the number of entries
 */
static int
count_entries() {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   return static_cast<int>(list->size(lock));
}

/** @brief Count the entries of the host name cache which resolved to a name
 * @param resolved_name the name
 * @return the number of entries holding this resolved name
 */
static int
count_resolved(const char *resolved_name) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   int count = 0;
   for (const ocs::comm::HostSpecPtr &spec : list->entries(lock)) {
      if (spec->resolved_name == resolved_name) {
         count++;
      }
   }
   return count;
}

/** @brief Tell whether the cache has an entry looked up by a name
 * @param unresolved_name the name
 * @return true if the name index of the cache finds the entry
 */
static bool
has_name_entry(const char *unresolved_name) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   return list->find(lock, unresolved_name) != nullptr;
}

/** @brief Remove all entries from the host name cache */
static void
clear_entries() {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   list->remove_if(lock, [](const cl_com_host_spec_t &) {
      return true;
   });
}

/**
 * @brief Forgetting a host removes its name and address entries and keeps other hosts
 * @return nothing; CHECK records the results
 */
static void
test_forget_host() {
   printf("\n--- HCACHE: forget a host ---\n");
   cl_com_set_resolve_method(CL_SHORT, nullptr);
   clear_entries();

   bool added = add_entry("node1", "node1.example.com", "10.0.0.1") &&
                add_entry(nullptr, "node1.example.com", "10.0.0.1") &&
                add_entry(nullptr, "old-name.example.com", "10.0.0.1") &&
                add_entry("node2", "node2.example.com", "10.0.0.2") &&
                add_entry(nullptr, "node2.example.com", "10.0.0.2");
   CHECK(1, "HCACHE: the cache holds 5 entries", added && count_entries() == 5);

   int removed = -1;
   int ret = cl_com_host_list_forget_host("node1", &removed);
   CHECK(2, "HCACHE: forgetting node1 succeeds and removes 3 entries",
         ret == CL_RETVAL_OK && removed == 3);
   CHECK(3, "HCACHE: no entry of node1 is left", !has_name_entry("node1") &&
         count_resolved("node1.example.com") == 0 && count_resolved("old-name.example.com") == 0);
   CHECK(4, "HCACHE: the entries of node2 are kept",
         has_name_entry("node2") && count_resolved("node2.example.com") == 2 &&
         count_entries() == 2);

   ret = cl_com_host_list_forget_host("node2.example.com", &removed);
   CHECK(5, "HCACHE: the long name of node2 removes its entries with short host names",
         ret == CL_RETVAL_OK && removed == 2 && count_entries() == 0);

   ret = cl_com_host_list_forget_host("unknown", &removed);
   CHECK(6, "HCACHE: forgetting a host the cache does not know removes nothing",
         ret == CL_RETVAL_OK && removed == 0);
}

/**
 * @brief With long host names, a host in another domain is another host
 * @return nothing; CHECK records the results
 */
static void
test_forget_host_long() {
   printf("\n--- HCACHE: forget a host, long host names ---\n");
   cl_com_set_resolve_method(CL_LONG, const_cast<char *>("example.com"));
   clear_entries();

   bool added = add_entry("node3", "node3.example.com", "10.0.0.3") &&
                add_entry(nullptr, "node3.example.com", "10.0.0.3") &&
                add_entry("node3.other.org", "node3.other.org", "10.0.1.3");
   CHECK(11, "HCACHE: the cache holds 3 entries", added && count_entries() == 3);

   int removed = -1;
   int ret = cl_com_host_list_forget_host("node3.example.com", &removed);
   CHECK(12, "HCACHE: forgetting node3.example.com removes the entries of the default domain",
         ret == CL_RETVAL_OK && removed == 2 && !has_name_entry("node3"));
   CHECK(13, "HCACHE: node3.other.org is kept",
         has_name_entry("node3.other.org") && count_entries() == 1);

   clear_entries();
   cl_com_set_resolve_method(CL_SHORT, nullptr);
}

/** @brief The name HCACHE-04 resolves twice at once */
static const char *const RACE_HOST = "localhost";

/** @brief Log message of cl_com_cached_gethostbyname() when a name is not in the cache, before it is resolved */
static const char *const NOT_IN_CACHE_MESSAGE = "NOT found in cache, unresolved name:";

/** @brief Whether HCACHE-04 runs and its second resolution was not started yet; read by the log of both threads */
static std::atomic<bool> race_armable{false};

/** @brief Log message of cl_com_host_list_refresh() when it resolves an entry of its copy, with the cache unlocked */
static const char *const REFRESH_RESOLVE_MESSAGE = "resolving host:";

/** @brief The name HCACHE-05 adds while the refresh resolves its copy */
static const char *const REFRESH_ADDED_HOST = "added-during-refresh";

/** @brief Whether HCACHE-05 runs and has not added its entry yet */
static std::atomic<bool> refresh_armable{false};

/** @brief Whether HCACHE-05 added its entry during the refresh */
static bool refresh_added = false;

/** @brief Result of the second resolution of HCACHE-04 */
static int race_result = CL_RETVAL_UNKNOWN;

/** @brief Guards race_done */
static pthread_mutex_t race_mutex = PTHREAD_MUTEX_INITIALIZER;

/** @brief Signals race_done */
static pthread_cond_t race_cond = PTHREAD_COND_INITIALIZER;

/** @brief Whether the second resolution of HCACHE-04 returned */
static bool race_done = false;

/** @brief Whether the second resolution of HCACHE-04 returned while the first one waited for it */
static bool race_done_in_time = false;

/** @brief The thread of the second resolution of HCACHE-04 */
static pthread_t race_thread{};

/** @brief Whether race_thread was started */
static bool race_thread_started = false;

/** @brief Thread of HCACHE-04: resolves RACE_HOST through the cache and tells the waiting thread
 * @param arg unused
 * @return nullptr
 */
static void *
race_resolve([[maybe_unused]] void *arg) {
   std::string name;
   const int ret = cl_com_cached_gethostbyname(RACE_HOST, &name, nullptr, nullptr, nullptr);
   pthread_mutex_lock(&race_mutex);
   race_result = ret;
   race_done = true;
   pthread_cond_signal(&race_cond);
   pthread_mutex_unlock(&race_mutex);
   return nullptr;
}

/** @brief Time hook action of HCACHE-04: starts the second resolution and waits up to 5 seconds for it
 *
 * The first resolution runs it after it resolved the name, while the cache is unlocked. A resolution that held
 * the cache lock here would make the second one wait for the lock; the timeout then lets the first one go on.
 *
 * @return nothing
 */
static void
start_race() {
   race_done = false;
   race_done_in_time = false;
   race_thread_started = pthread_create(&race_thread, nullptr, race_resolve, nullptr) == 0;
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

/** @brief Flush function of the commlib log: prints errors, drops the messages, arms the hook of HCACHE-04 and
 * adds the entry of HCACHE-05
 *
 * Called without the log list lock; a message logged in here, e.g. by adding an entry to the cache, is only
 * queued until the next flush.
 *
 * @param entries the messages in the order they were logged
 * @return CL_RETVAL_OK
 */
static int
log_flush(const std::vector<ocs::comm::LogEntry> &entries) {
   for (const ocs::comm::LogEntry &entry : entries) {
      if (entry.message == NOT_IN_CACHE_MESSAGE && entry.parameter == RACE_HOST &&
          race_armable.exchange(false)) {
         ocs::test::arm_time_hook(start_race);
      }
      if (entry.message == REFRESH_RESOLVE_MESSAGE && entry.parameter == RACE_HOST &&
          refresh_armable.exchange(false)) {
         refresh_added = add_entry(REFRESH_ADDED_HOST, "added-during-refresh.example.com", "192.0.2.5");
      }
      if (entry.type == CL_LOG_ERROR && !entry.message.empty()) {
         printf("   commlib error: %s %s\n", entry.message.c_str(), entry.parameter.c_str());
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Count the entries of the host name cache which were looked up by a name
 * @param unresolved_name the name
 * @return the number of entries holding this unresolved name
 */
static int
count_unresolved(const char *unresolved_name) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   int count = 0;
   for (const ocs::comm::HostSpecPtr &spec : list->entries(lock)) {
      if (spec->unresolved_name == unresolved_name) {
         count++;
      }
   }
   return count;
}

/**
 * @brief Two threads resolve the same name at once: the cache holds it once
 * @return nothing; CHECK records the results
 */
static void
test_resolve_race() {
   printf("\n--- HCACHE: two threads resolve the same name ---\n");
   clear_entries();

   race_result = CL_RETVAL_UNKNOWN;
   race_armable = true;
   std::string name;
   const int ret = cl_com_cached_gethostbyname(RACE_HOST, &name, nullptr, nullptr, nullptr);
   race_armable = false;
   ocs::test::disarm_time_hook();
   if (race_thread_started) {
      pthread_join(race_thread, nullptr);
      race_thread_started = false;
   }

   const int count = count_unresolved(RACE_HOST);
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   ocs::comm::HostList::Lock lock = list->lock();
   const cl_com_host_spec_t *hashed = list->find(lock, RACE_HOST);
   const cl_com_host_spec_t *first = list->entries(lock).empty() ? nullptr : list->entries(lock).front().get();
   lock.unlock();
   printf("   first resolution: %s (%s), second resolution: %s (%s), entries for %s: %d\n",
          cl_get_error_text(ret), !name.empty() ? name.c_str() : "no name", cl_get_error_text(race_result),
          race_done_in_time ? "while the first one waited" : "after the first one", RACE_HOST, count);

   CHECK(31, "HCACHE: the second resolution ran while the first one was resolving the name",
         ocs::test::time_hook_fired.load());
   CHECK(32, "HCACHE: both resolutions return the same result", ret == race_result);
   CHECK(33, "HCACHE: the cache holds the name once", count == 1);
   CHECK(34, "HCACHE: the name index finds the entry of the cache", hashed != nullptr && hashed == first);

   clear_entries();
}

/** @brief Make an entry of the cache due for a new resolution, and the cache due for a refresh
 * @param unresolved_name the name the entry was looked up by
 * @return true if the entry was found
 */
static bool
make_due(const char *unresolved_name) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   ocs::comm::HostListConfig &config = list->config(lock);
   cl_com_host_spec_t *spec = list->find(lock, unresolved_name);
   if (spec != nullptr) {
      spec->last_resolve_time = time(nullptr) - static_cast<long>(config.entry_update_time) - 10;
      config.last_refresh_time = 0;
   }
   return spec != nullptr;
}

/** @brief Tell when the entry of a name was resolved last
 * @param unresolved_name the name the entry was looked up by
 * @return the time, or 0 when the cache has no entry for the name
 */
static long
resolve_time(const char *unresolved_name) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   const ocs::comm::HostList::Lock lock = list->lock();
   const cl_com_host_spec_t *spec = list->find(lock, unresolved_name);
   return spec != nullptr ? spec->last_resolve_time : 0;
}

/**
 * @brief An entry added while the refresh resolves its copy stays in the cache
 * @return nothing; CHECK records the results
 */
static void
test_refresh_keeps_added() {
   printf("\n--- HCACHE: an entry added during a refresh ---\n");
   clear_entries();

   const long before = time(nullptr);
   const bool prepared = add_entry(RACE_HOST, RACE_HOST, "127.0.0.1") && make_due(RACE_HOST);
   CHECK(41, "HCACHE: the cache holds an entry due for a new resolution", prepared && count_entries() == 1);

   refresh_added = false;
   refresh_armable = true;
   const int ret = cl_com_host_list_refresh(cl_com_get_host_list().get());
   refresh_armable = false;

   printf("   refresh: %s, entries: %d\n", cl_get_error_text(ret), count_entries());
   CHECK(42, "HCACHE: an entry was added while the refresh resolved its copy", refresh_added);
   CHECK(43, "HCACHE: the refresh succeeds and resolved the due entry again",
         ret == CL_RETVAL_OK && resolve_time(RACE_HOST) >= before);
   CHECK(44, "HCACHE: the entry added during the refresh is in the cache and its name index",
         has_name_entry(REFRESH_ADDED_HOST) && count_unresolved(REFRESH_ADDED_HOST) == 1 &&
         count_unresolved(RACE_HOST) == 1 && count_entries() == 2);

   clear_entries();
}

/**
 * @brief An address whose name resolves to another name returns an error and no resolver result
 * @return nothing; CHECK records the results
 */
static void
test_addr_mismatch_returns_nothing() {
   printf("\n--- HCACHE: an address whose name does not resolve back ---\n");
   clear_entries();

   char local_name[CL_MAXHOSTNAMELEN + 1]{};
   struct in_addr addr{};
   struct hostent *reverse = nullptr;
   if (gethostname(local_name, sizeof(local_name) - 1) == 0) {
      struct hostent *forward = sge_gethostbyname(local_name, nullptr);
      if (forward != nullptr && forward->h_addr_list != nullptr && forward->h_addr_list[0] != nullptr) {
         memcpy(&addr, forward->h_addr_list[0], sizeof(addr));
         reverse = sge_gethostbyaddr(&addr, nullptr);
      }
      sge_free_hostent(&forward);
   }
   if (reverse == nullptr || reverse->h_name == nullptr || strcasecmp(reverse->h_name, "localhost") == 0) {
      sge_free_hostent(&reverse);
      ocs::module_test::unsupported("the address of this host does not resolve back to a name other than localhost");
      return;
   }

   /* the name the address resolves to is cached as resolving to another host */
   const bool added = add_entry(reverse->h_name, "mismatch-host.invalid", "192.0.2.9", reverse);
   printf("   address of %s resolves to %s\n", local_name, reverse->h_name);
   CHECK(51, "HCACHE: the cache resolves the name of the address to another host", added);

   std::string name;
   struct hostent *he = nullptr;
   const int ret = cl_com_cached_gethostbyaddr(&addr, &name, &he, nullptr);
   printf("   cl_com_cached_gethostbyaddr() returned %s\n", cl_get_error_text(ret));
   CHECK(52, "HCACHE: resolving the address fails", ret == CL_RETVAL_GETHOSTADDR_ERROR);
   CHECK(53, "HCACHE: no name and no resolver result is returned with the error", name.empty() && he == nullptr);

   sge_free_hostent(&he);
   sge_free_hostent(&reverse);
   clear_entries();
}

/** @brief Tell whether the cache uses the given times
 * @param life_time      expected life time
 * @param update_time    expected update time
 * @param reresolve_time expected reresolve time
 * @return true if all three match
 */
static bool
times_are(unsigned long life_time, unsigned long update_time, unsigned long reresolve_time) {
   const std::shared_ptr<ocs::comm::HostList> list = cl_com_get_host_list();
   if (list == nullptr) {
      return false;
   }
   const ocs::comm::HostList::Lock lock = list->lock();
   const ocs::comm::HostListConfig &config = list->config(lock);
   return config.entry_life_time == life_time && config.entry_update_time == update_time &&
          config.entry_reresolve_time == reresolve_time;
}

/**
 * @brief Times are taken over only together and only if they fit together
 * @return nothing; CHECK records the results
 */
static void
test_set_times() {
   printf("\n--- HCACHE: cache times ---\n");
   CHECK(21, "HCACHE: the defaults are 600, 120 and 60 seconds",
         times_are(CL_HOST_LIST_DEFAULT_LIFE_TIME, CL_HOST_LIST_DEFAULT_UPDATE_TIME,
                   CL_HOST_LIST_DEFAULT_RERESOLVE_TIME));

   CHECK(22, "HCACHE: 300, 20 and 10 seconds are taken over",
         cl_com_set_host_list_times(300, 20, 10) == CL_RETVAL_OK && times_are(300, 20, 10));
   CHECK(23, "HCACHE: 0 keeps a time",
         cl_com_set_host_list_times(0, 30, 0) == CL_RETVAL_OK && times_are(300, 30, 10));
   CHECK(24, "HCACHE: an update time not below the life time is refused, nothing changes",
         cl_com_set_host_list_times(30, 30, 0) == CL_RETVAL_PARAMS && times_are(300, 30, 10));
   CHECK(25, "HCACHE: a reresolve time not below the update time is refused",
         cl_com_set_host_list_times(0, 0, 30) == CL_RETVAL_PARAMS && times_are(300, 30, 10));
   CHECK(26, "HCACHE: a life time above one day is refused",
         cl_com_set_host_list_times(CL_HOST_LIST_MAX_LIFE_TIME + 1, 0, 0) == CL_RETVAL_PARAMS &&
         times_are(300, 30, 10));

   setenv("SGE_COMMLIB_HOST_LIST_UPDATE_TIME", "45", 1);
   CHECK(27, "HCACHE: a time set by the environment of the daemon is kept",
         cl_com_set_host_list_times(400, 60, 0) == CL_RETVAL_OK && times_are(400, 30, 10));
   unsetenv("SGE_COMMLIB_HOST_LIST_UPDATE_TIME");

   cl_com_set_host_list_times(CL_HOST_LIST_DEFAULT_LIFE_TIME, CL_HOST_LIST_DEFAULT_UPDATE_TIME,
                              CL_HOST_LIST_DEFAULT_RERESOLVE_TIME);
}

/** @brief Resolver threads of HCACHE-07 run while this is false */
static std::atomic<bool> cleanup_race_stop{false};
/** @brief Resolutions of the resolver threads of HCACHE-07 that did not return CL_RETVAL_OK */
static std::atomic<int> cleanup_race_failures{0};
/** @brief Resolutions of the resolver threads of HCACHE-07 */
static std::atomic<long> cleanup_race_resolutions{0};

/** @brief Resolver thread of HCACHE-07: resolves localhost until told to stop
 *
 * @param arg unused
 * @return nullptr
 */
static void *
cleanup_race_resolve([[maybe_unused]] void *arg) {
   while (!cleanup_race_stop.load()) {
      std::string name;
      if (cl_com_cached_gethostbyname("localhost", &name, nullptr, nullptr, nullptr) != CL_RETVAL_OK) {
         ++cleanup_race_failures;
      }
      ++cleanup_race_resolutions;
   }
   return nullptr;
}

/** @brief HCACHE-07: the host name cache outlives cl_com_cleanup_commlib() for a thread that still uses it
 *
 * @return nothing; CHECK records the results
 */
static void
test_list_outlives_cleanup() {
   // a reference taken before the cleanup stays valid after it
   const std::shared_ptr<ocs::comm::HostList> held = cl_com_get_host_list();
   const bool added = held != nullptr && add_entry("keepme", "keepme.example.com", "192.0.2.77");
   cl_com_cleanup_commlib();
   const bool getter_empty = cl_com_get_host_list() == nullptr;
   bool still_found = false;
   if (held != nullptr) {
      const ocs::comm::HostList::Lock lock = held->lock();
      still_found = held->find(lock, "keepme") != nullptr;
   }
   CHECK(61, "after the cleanup the getter returns no cache", added && getter_empty);
   CHECK(62, "a cache taken before the cleanup is still usable after it", still_found);

   // resolver threads keep resolving while the commlib is cleaned up and set up again
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, log_flush);
   constexpr int THREADS = 4;
   constexpr int CYCLES = 50;
   pthread_t threads[THREADS];
   int started = 0;
   cleanup_race_stop = false;
   for (int i = 0; i < THREADS; ++i) {
      if (pthread_create(&threads[i], nullptr, cleanup_race_resolve, nullptr) == 0) {
         ++started;
      }
   }
   for (int cycle = 0; cycle < CYCLES; ++cycle) {
      usleep(2000);
      cl_com_cleanup_commlib();
      usleep(500);
      cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, log_flush);
   }
   cleanup_race_stop = true;
   for (int i = 0; i < started; ++i) {
      pthread_join(threads[i], nullptr);
   }
   printf("   %ld resolutions during %d cleanups\n", cleanup_race_resolutions.load(), CYCLES);
   CHECK(63, "the resolver threads ran", started == THREADS && cleanup_race_resolutions.load() > 0);
   CHECK(64, "every resolution during the cleanups succeeded", cleanup_race_failures.load() == 0);
}

/** @brief The names main() gives SGE_COMMLIB_DEBUG_RESOLVE, read by HCACHE-08 */
static constexpr const char *DEBUG_RESOLVE_HOSTS = "hcache-debug-a,hcache-debug-b";
/** @brief The names main() gives SGE_COMMLIB_DEBUG_NO_RESOLVE, read by HCACHE-08 */
static constexpr const char *DEBUG_NO_RESOLVE_HOSTS = "hcache-debug-none localhost-not";

/** @brief HCACHE-08: the debug host lists match whole names and outlive the commlib cleanup
 *
 * @return nothing; CHECK records the results
 */
static void
test_debug_host_lists() {
   std::string name;
   const int resolve_ret = cl_com_cached_gethostbyname("hcache-debug-b", &name, nullptr, nullptr, nullptr);
   const bool resolved_as_is = resolve_ret == CL_RETVAL_OK && name == "hcache-debug-b";
   CHECK(71, "a name of SGE_COMMLIB_DEBUG_RESOLVE resolves to itself", resolved_as_is);

   const int refused_ret = cl_com_cached_gethostbyname("hcache-debug-none", &name, nullptr, nullptr, nullptr);
   CHECK(72, "a name of SGE_COMMLIB_DEBUG_NO_RESOLVE fails to resolve", refused_ret == CL_RETVAL_GETHOSTNAME_ERROR);

   // "localhost" is part of "localhost-not": a substring match refused it
   const int partial_ret = cl_com_cached_gethostbyname("localhost", &name, nullptr, nullptr, nullptr);
   CHECK(73, "a name that is only part of a name of SGE_COMMLIB_DEBUG_NO_RESOLVE resolves",
         partial_ret == CL_RETVAL_OK);

   cl_com_cleanup_commlib();
   const bool kept = cl_com_get_resolvable_hosts() == DEBUG_RESOLVE_HOSTS &&
                     cl_com_get_unresolvable_hosts() == DEBUG_NO_RESOLVE_HOSTS;
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, log_flush);
   CHECK(74, "the debug host lists outlive the commlib cleanup", kept);
}

/** @brief HCACHE-09: an empty name fails to resolve and leaves no entry
 *
 * In the cache an empty unresolved name marks an entry looked up by address, so the name must not get an entry of
 * its own.
 *
 * @return nothing; CHECK records the results
 */
static void
test_empty_name() {
   clear_entries();
   // the name is cleared on entry, so after an error it is empty whatever it held before
   std::string name = "stale-name";
   const int ret = cl_com_cached_gethostbyname("", &name, nullptr, nullptr, nullptr);
   const bool no_name = name.empty();
   CHECK(81, "an empty name fails to resolve", ret == CL_RETVAL_GETHOSTNAME_ERROR && no_name);
   CHECK(82, "an empty name leaves no entry and the name index finds none", count_entries() == 0 &&
         !has_name_entry(""));
   clear_entries();
}

/** @brief Tell whether a hostent handed out by the cache holds the resolver result HCACHE-10 put into it
 * @param he the hostent, may be nullptr
 * @param name the expected official name
 * @return true if name, aliases, address type, address length and addresses match, in this order
 */
static bool
hostent_matches(const struct hostent *he, const char *name) {
   if (he == nullptr || he->h_name == nullptr || strcmp(he->h_name, name) != 0 || he->h_addrtype != AF_INET ||
       he->h_length != static_cast<int>(sizeof(struct in_addr)) || he->h_aliases == nullptr ||
       he->h_addr_list == nullptr) {
      return false;
   }
   const char *const aliases[] = {"alias-one", "alias-two"};
   const char *const addresses[] = {"192.0.2.21", "198.51.100.22"};
   for (int i = 0; i < 2; ++i) {
      struct in_addr expected{};
      if (he->h_aliases[i] == nullptr || strcmp(he->h_aliases[i], aliases[i]) != 0 || he->h_addr_list[i] == nullptr ||
          inet_pton(AF_INET, addresses[i], &expected) != 1 ||
          memcmp(he->h_addr_list[i], &expected, sizeof(expected)) != 0) {
         return false;
      }
   }
   return he->h_aliases[2] == nullptr && he->h_addr_list[2] == nullptr;
}

/** @brief HCACHE-10: the cache hands out the resolver result it holds unchanged
 *
 * An entry holds the name, the aliases and the addresses of the resolver result; the hostent the cache hands out
 * is made from them and must hold them in the order and byte order the resolver returned them.
 *
 * @return nothing; CHECK records the results
 */
static void
test_hostent_round_trip() {
   clear_entries();
   char alias_one[] = "alias-one";
   char alias_two[] = "alias-two";
   char *aliases[] = {alias_one, alias_two, nullptr};
   struct in_addr first{};
   struct in_addr second{};
   const bool parsed =
         inet_pton(AF_INET, "192.0.2.21", &first) == 1 && inet_pton(AF_INET, "198.51.100.22", &second) == 1;
   char *addr_list[] = {reinterpret_cast<char *>(&first), reinterpret_cast<char *>(&second), nullptr};
   char host_name[] = "round-trip-host.invalid";
   struct hostent he{};
   he.h_name = host_name;
   he.h_aliases = aliases;
   he.h_addrtype = AF_INET;
   he.h_length = sizeof(struct in_addr);
   he.h_addr_list = addr_list;

   const bool added = parsed && add_entry(host_name, host_name, "192.0.2.21", &he) &&
                      add_entry(nullptr, host_name, "198.51.100.22", &he);
   CHECK(91, "the cache holds an entry by name and one by address", added && count_entries() == 2);

   std::string name;
   struct in_addr addr{};
   struct hostent *copy = nullptr;
   int ret = cl_com_cached_gethostbyname(host_name, &name, &addr, &copy, nullptr);
   CHECK(92, "resolving the name returns the name, the first address and the resolver result",
         ret == CL_RETVAL_OK && name == host_name && addr.s_addr == first.s_addr &&
         hostent_matches(copy, host_name));
   sge_free_hostent(&copy);

   ret = cl_com_cached_gethostbyaddr(&second, &name, &copy, nullptr);
   CHECK(93, "resolving the address returns the name and the resolver result",
         ret == CL_RETVAL_OK && name == host_name && hostent_matches(copy, host_name));
   sge_free_hostent(&copy);
   clear_entries();
}

/** @brief HCACHE-11: the address fallback leaves a hostent the caller still holds alone (CS-3468)
 *
 * cl_com_cached_gethostbyaddr() refuses a `*he_copy` that is not empty. With a name format set, its fallback freed
 * that hostent and returned a new one: a caller still using its pointer read freed memory. The test relies on
 * 192.0.2.99 (TEST-NET-1) having no PTR record.
 *
 * @return nothing; CHECK records the results
 */
static void
test_fallback_keeps_callers_hostent() {
   clear_entries();
   cl_commlib_set_address_from_hostname("fallback-%d-%d-%d-%d");
   struct in_addr addr{};
   const bool parsed = inet_pton(AF_INET, "192.0.2.99", &addr) == 1;
   std::string name;
   struct hostent *held = nullptr;
   int ret = parsed ? cl_com_cached_gethostbyaddr(&addr, &name, &held, nullptr) : CL_RETVAL_PARAMS;
   CHECK(101, "an address nothing resolves gets the name the format makes of it and a hostent",
         ret == CL_RETVAL_OK && name == "fallback-192-0-2-99" && held != nullptr &&
         std::string(held->h_name) == "fallback-192-0-2-99");

   struct hostent *const kept = held;
   name = "stale";
   ret = held != nullptr ? cl_com_cached_gethostbyaddr(&addr, &name, &held, nullptr) : CL_RETVAL_UNKNOWN;
   CHECK(102, "a second call with the hostent still held is refused with CL_RETVAL_PARAMS, the hostent is the "
              "caller's, unchanged and not freed, the name is cleared",
         ret == CL_RETVAL_PARAMS && held == kept && kept != nullptr &&
         std::string(kept->h_name) == "fallback-192-0-2-99" && name.empty());
   sge_free_hostent(&held);
   cl_commlib_set_address_from_hostname(nullptr);
   clear_entries();
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   unsetenv("SGE_COMMLIB_HOST_LIST_LIFE_TIME");
   unsetenv("SGE_COMMLIB_HOST_LIST_UPDATE_TIME");
   unsetenv("SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME");
   // read once by the first setup below and kept until the process exits; HCACHE-07 resolves while the commlib
   // is cleaned up, HCACHE-08 checks the names
   setenv("SGE_COMMLIB_DEBUG_RESOLVE", DEBUG_RESOLVE_HOSTS, 1);
   setenv("SGE_COMMLIB_DEBUG_NO_RESOLVE", DEBUG_NO_RESOLVE_HOSTS, 1);
   unsetenv("SGE_ADDRESS_FROM_HOSTNAME");
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, log_flush);

   int ret = ocs::module_test::run(argc, argv, {
      {"HCACHE-01", "forget a host in the host name cache (CS-3272)",
       "cl_com_host_list_forget_host() removes the entries of the host's name and address and "
       "keeps the entries of other hosts",
       {"put entries of node1 (name, address, and the address under an old name) and node2 into "
        "the cache",
        "forget node1, then node2 by its long name, then an unknown host"},
       "node1 leaves 3 entries, node2 2, the unknown host none; other entries stay",
       {}, {1, 2, 3, 4, 5, 6}, test_forget_host},
      {"HCACHE-02", "forget a host with long host names (CS-3272)",
       "with long host names and a default domain, only the host in the default domain is removed",
       {"put entries of node3 and node3.other.org into the cache", "forget node3.example.com"},
       "the entries of node3 are removed, node3.other.org stays",
       {}, {11, 12, 13}, test_forget_host_long},
      {"HCACHE-03", "times of the host name cache (CS-3272)",
       "cl_com_set_host_list_times() takes over times which fit together, keeps the current ones "
       "otherwise, and keeps a time set by the environment",
       {"set valid times", "set times which do not fit together", "set a time also set by the "
        "environment"},
       "valid times are used, invalid ones change nothing, the environment wins",
       {}, {21, 22, 23, 24, 25, 26, 27}, test_set_times},
      {"HCACHE-04", "two threads resolve the same name at once (CS-3347)",
       "cl_com_cached_gethostbyname() looks the cache up again when it locks the cache to add a name it resolved, "
       "and takes the entry another thread added in the meantime instead of adding the name a second time",
       {"resolve localhost through the empty cache; after the name was resolved and before the cache is locked "
        "again, resolve localhost in a second thread and wait up to 5 seconds for it"},
       "both resolutions return the same result, the cache holds localhost once and its name index finds that entry",
       {}, {31, 32, 33, 34}, test_resolve_race},
      {"HCACHE-05", "an entry is added while the cache is refreshed (CS-3347)",
       "cl_com_host_list_refresh() puts the resolved copy back by replacing the copied entries, and keeps an entry "
       "another thread added while the copy was resolved",
       {"put an entry for localhost into the cache that is due for a new resolution",
        "refresh the cache; when it logs that it resolves localhost in its copy, add another entry"},
       "the refresh succeeds and resolved localhost again; the added entry is in the cache and its name index",
       {}, {41, 42, 43, 44}, test_refresh_keeps_added},
      {"HCACHE-06", "an address whose name resolves to another host (CS-3347)",
       "cl_com_cached_gethostbyaddr() returns no copy of the resolver result with the error it returns when the "
       "name of an address does not resolve back to it",
       {"resolve the name of this host and the name its address resolves to",
        "cache that name as resolving to another host", "resolve the address through the cache"},
       "the resolution fails with CL_RETVAL_GETHOSTADDR_ERROR and returns neither a name nor a resolver result; "
       "skipped when the address of the host resolves to no name or to localhost",
       {}, {51, 52, 53}, test_addr_mismatch_returns_nothing},
      {"HCACHE-07", "the host name cache outlives the commlib cleanup for its users (CS-3426)",
       "cl_com_get_host_list() shares the cache: cl_com_cleanup_commlib() drops only the global reference, a thread "
       "that still resolves keeps the cache alive until it is done",
       {"take the cache, add an entry, clean the commlib up, look the entry up in the cache taken before",
        "resolve localhost in four threads while the commlib is cleaned up and set up again 50 times"},
       "the getter returns no cache after the cleanup, the cache taken before still finds the entry; every "
       "resolution succeeds and nothing crashes (a freed cache would be used without the sharing)",
       {}, {61, 62, 63, 64}, test_list_outlives_cleanup},
      {"HCACHE-08", "the debug host lists match whole names and outlive the cleanup",
       "SGE_COMMLIB_DEBUG_RESOLVE and SGE_COMMLIB_DEBUG_NO_RESOLVE are read by the first cl_com_setup_commlib() "
       "and kept until the process exits; cl_com_cached_gethostbyname() compares whole names with them",
       {"resolve a name of each list", "resolve localhost while SGE_COMMLIB_DEBUG_NO_RESOLVE holds localhost-not",
        "clean the commlib up and read both lists"},
       "the listed names resolve to themselves or fail; localhost resolves; the lists are unchanged after the "
       "cleanup",
       {}, {71, 72, 73, 74}, test_debug_host_lists},
      {"HCACHE-09", "an empty name fails to resolve and leaves no entry",
       "cl_com_cached_gethostbyname() refuses an empty name before the cache: there an empty name marks an entry "
       "looked up by address",
       {"resolve the empty name"},
       "the resolution fails with CL_RETVAL_GETHOSTNAME_ERROR and the cache holds no entry for it",
       {}, {81, 82}, test_empty_name},
      {"HCACHE-10", "the cache hands out the resolver result it holds unchanged",
       "an entry holds the name, the aliases and the addresses of the resolver result by value; the hostent "
       "cl_com_cached_gethostbyname() and cl_com_cached_gethostbyaddr() hand out is made from them",
       {"put an entry by name and one by address into the cache, both holding a result with two aliases and two "
        "addresses", "resolve the name and the second address through the cache"},
       "both return the name and a hostent with the aliases and addresses in their order and byte order; the "
       "name also returns the first address",
       {}, {91, 92, 93}, test_hostent_round_trip},
      {"HCACHE-11", "the address fallback leaves the caller's hostent alone (CS-3468)",
       "cl_com_cached_gethostbyaddr() refuses a hostent the caller still holds in *he_copy instead of freeing it in "
       "the fallback that builds a name from the address",
       {"set a name format", "resolve an address nothing knows: the fallback builds the name and a hostent",
        "resolve it again while still holding that hostent"},
       "the second call returns CL_RETVAL_PARAMS and leaves the hostent as it is",
       {}, {101, 102}, test_fallback_keeps_callers_hostent},
   });

   cl_com_cleanup_commlib();
   return ret;
}
