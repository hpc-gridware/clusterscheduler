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
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <arpa/inet.h>

#include "uti/sge_stdlib.h"

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_host_list.h"

#include "ocs_module_test.h"

/** @brief Put an entry into the host name cache of the commlib
 *
 * @param unresolved_name the name the entry was looked up by, nullptr for an address entry
 * @param resolved_name   the name the lookup returned
 * @param address         the address in dotted notation
 * @return true if the entry was added
 */
static bool
add_entry(const char *unresolved_name, const char *resolved_name, const char *address) {
   auto *spec = reinterpret_cast<cl_com_host_spec_t *>(sge_malloc(sizeof(cl_com_host_spec_t)));
   if (spec == nullptr) {
      return false;
   }
   memset(spec, 0, sizeof(cl_com_host_spec_t));
   spec->unresolved_name = unresolved_name != nullptr ? strdup(unresolved_name) : nullptr;
   spec->resolved_name = strdup(resolved_name);
   spec->in_addr = reinterpret_cast<struct in_addr *>(sge_malloc(sizeof(struct in_addr)));
   if (spec->in_addr == nullptr || inet_pton(AF_INET, address, spec->in_addr) != 1) {
      cl_com_free_hostspec(&spec);
      return false;
   }
   spec->resolve_error = CL_RETVAL_OK;
   spec->creation_time = time(nullptr);
   spec->last_resolve_time = spec->creation_time;
   return cl_host_list_append_host(cl_com_get_host_list(), spec, 1) == CL_RETVAL_OK;
}

/** @brief Count the entries of the host name cache
 * @return the number of entries
 */
static int
count_entries() {
   cl_raw_list_t *list = cl_com_get_host_list();
   cl_raw_list_lock(list);
   int count = 0;
   for (cl_host_list_elem_t *elem = cl_host_list_get_first_elem(list); elem != nullptr;
        elem = cl_host_list_get_next_elem(elem)) {
      count++;
   }
   cl_raw_list_unlock(list);
   return count;
}

/** @brief Count the entries of the host name cache which resolved to a name
 * @param resolved_name the name
 * @return the number of entries holding this resolved name
 */
static int
count_resolved(const char *resolved_name) {
   cl_raw_list_t *list = cl_com_get_host_list();
   cl_raw_list_lock(list);
   int count = 0;
   for (cl_host_list_elem_t *elem = cl_host_list_get_first_elem(list); elem != nullptr;
        elem = cl_host_list_get_next_elem(elem)) {
      if (elem->host_spec->resolved_name != nullptr &&
          strcmp(elem->host_spec->resolved_name, resolved_name) == 0) {
         count++;
      }
   }
   cl_raw_list_unlock(list);
   return count;
}

/** @brief Tell whether the cache has an entry looked up by a name
 * @param unresolved_name the name
 * @return true if the hash table of the cache finds the entry
 */
static bool
has_name_entry(const char *unresolved_name) {
   cl_raw_list_t *list = cl_com_get_host_list();
   cl_raw_list_lock(list);
   bool found = cl_host_list_get_elem_host(list, unresolved_name) != nullptr;
   cl_raw_list_unlock(list);
   return found;
}

/** @brief Remove all entries from the host name cache */
static void
clear_entries() {
   cl_raw_list_t *list = cl_com_get_host_list();
   cl_host_list_data_t *ldata = cl_host_list_get_data(list);
   cl_raw_list_lock(list);
   cl_host_list_elem_t *elem;
   while ((elem = cl_host_list_get_first_elem(list)) != nullptr) {
      if (elem->host_spec->unresolved_name != nullptr && ldata->ht != nullptr) {
         sge_htable_delete(ldata->ht, elem->host_spec->unresolved_name);
      }
      cl_raw_list_remove_elem(list, elem->raw_elem);
      cl_com_free_hostspec(&elem->host_spec);
      sge_free(&elem);
   }
   cl_raw_list_unlock(list);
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

/** @brief Tell whether the cache uses the given times
 * @param life_time      expected life time
 * @param update_time    expected update time
 * @param reresolve_time expected reresolve time
 * @return true if all three match
 */
static bool
times_are(unsigned long life_time, unsigned long update_time, unsigned long reresolve_time) {
   const cl_host_list_data_t *ldata = cl_host_list_get_data(cl_com_get_host_list());
   return ldata != nullptr && ldata->entry_life_time == life_time &&
          ldata->entry_update_time == update_time && ldata->entry_reresolve_time == reresolve_time;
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
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr);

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
   });

   cl_com_cleanup_commlib();
   return ret;
}
