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
 *  Portions of this software are Copyright (c) 2024-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <unistd.h>

#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"

#include <sge_rmon_macros.h>

int check_get_buffer_size() {
   int ret = EXIT_SUCCESS;
   int size;

   size = get_group_buffer_size();
   printf("get_group_buffer_size: %d\n", size);
   if (size < 100) {
      ret = EXIT_FAILURE;
   }

   size = get_pw_buffer_size();
   printf("get_pw_buffer_size: %d\n", size);
   if (size < 100) {
      ret = EXIT_FAILURE;
   }

   return ret;
}

int check_supplementary_groups() {
   printf("\n");
   int ret = EXIT_SUCCESS;
   int amount1;
   ocs_grp_elem_t *grp_array;
   char error_str[MAX_STRING_SIZE];
   if (!ocs_get_groups(&amount1, &grp_array, error_str, sizeof(error_str))) {
      fprintf(stderr, "ocs_get_groups(1) failed: %s\n", error_str);
      ret = EXIT_FAILURE;
   } else {
      for (int i = 0; i < amount1; i++) {
         printf("Group %d:\t" gid_t_fmt "\t%s\n", i, grp_array[i].id, grp_array[i].name);
      }
   }
   sge_free(&grp_array);

   printf("\n");
   DSTRING_STATIC(error_dstr, MAX_STRING_SIZE);
   uid_t uid = getuid();
   gid_t gid = getgid();
   char user[MAX_STRING_SIZE];
   sge_uid2user(uid, user, sizeof(user), MAX_NIS_RETRIES);
   int amount2;
   if (!ocs_get_groups(user, gid, &amount2, &grp_array, &error_dstr)) {
      fprintf(stderr, "ocs_get_groups(2) failed: %s\n", sge_dstring_get_string(&error_dstr));
      ret = EXIT_FAILURE;
   } else {
      if (amount1 != amount2) {
         fprintf(stderr, "ocs_get_groups() variants reported different amount of groups: %d vs. %d\n", amount1, amount2);
         ret = EXIT_FAILURE;
      } else {
         for (int i = 0; i < amount2; i++) {
            printf("Group %d:\t" gid_t_fmt "\t%s\n", i, grp_array[i].id, grp_array[i].name);
         }
      }
   }
   sge_free(&grp_array);

   return ret;
}

/** @brief A lookup of a missing entry must return faster than this (us), i.e. without a retry. */
static constexpr u_long64 MAX_NOT_FOUND_LOOKUP_TIME = 500000;

/**
 * @brief Check the duration of a lookup of a missing entry.
 *
 * @param what  description of the lookup for the output
 * @param start time the lookup started, from sge_get_gmt64()
 * @return true if the lookup returned without waiting for a retry
 */
static bool
check_lookup_time(const char *what, const u_long64 start) {
   const u_long64 duration = sge_get_gmt64() - start;
   printf("%s took " sge_u64 " us\n", what, duration);
   if (duration > MAX_NOT_FOUND_LOOKUP_TIME) {
      fprintf(stderr, "%s took " sge_u64 " us, a missing entry must not be retried\n", what,
              duration);
      return false;
   }
   return true;
}

/**
 * @brief Find a uid that has no password entry.
 *
 * @param uid receives the uid
 * @return true if one was found
 */
static bool
find_unused_uid(uid_t *uid) {
   char buffer[16384];
   for (uid_t candidate = 2147483000; candidate > 2147482000; candidate--) {
      struct passwd pw_entry{};
      struct passwd *pw = nullptr;
      if (getpwuid_r(candidate, &pw_entry, buffer, sizeof(buffer), &pw) == 0 && pw == nullptr) {
         *uid = candidate;
         return true;
      }
   }
   return false;
}

/**
 * @brief Find a gid that has no group entry.
 *
 * @param gid receives the gid
 * @return true if one was found
 */
static bool
find_unused_gid(gid_t *gid) {
   char buffer[16384];
   for (gid_t candidate = 2147483000; candidate > 2147482000; candidate--) {
      struct group gr_entry{};
      struct group *gr = nullptr;
      if (getgrgid_r(candidate, &gr_entry, buffer, sizeof(buffer), &gr) == 0 && gr == nullptr) {
         *gid = candidate;
         return true;
      }
   }
   return false;
}

/**
 * @brief Check that the lookup wrappers tell a missing user, group, uid or gid from a lookup error.
 *
 * A missing entry must be reported as "does not exist" (lookup error 0, return code 1) and
 * must not be retried, i.e. each lookup must return without the one second retry pause.
 * The current user must still be found. A failing name service can not be provoked here,
 * as it would affect all other processes of the host.
 *
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
static int
check_missing_entries() {
   int ret = EXIT_SUCCESS;

   char name[MAX_STRING_SIZE];
   snprintf(name, sizeof(name), "ocs_no_such_user_%d", static_cast<int>(getpid()));

   size_t size = get_pw_buffer_size();
   char *buffer = sge_malloc(size);
   struct passwd pw_entry{};
   struct passwd *pw = nullptr;
   if (getpwnam_r(name, &pw_entry, buffer, size, &pw) != 0 || pw != nullptr) {
      printf("skipping the checks of a missing user, %s exists or can't be looked up\n", name);
   } else {
      int lookup_error = -1;
      u_long64 start = sge_get_gmt64();
      pw = sge_getpwnam_r(name, &pw_entry, buffer, size, &lookup_error);
      if (pw != nullptr || lookup_error != 0) {
         fprintf(stderr, "sge_getpwnam_r(%s): expected \"does not exist\", got entry %p, "
                 "lookup error %d\n", name, static_cast<void *>(pw), lookup_error);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("sge_getpwnam_r() of a missing user", start)) {
         ret = EXIT_FAILURE;
      }

      start = sge_get_gmt64();
      uid_t uid;
      gid_t gid;
      int rc = sge_user2uid(name, &uid, &gid, MAX_NIS_RETRIES);
      if (rc != 1) {
         fprintf(stderr, "sge_user2uid(%s): expected 1, got %d\n", name, rc);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("sge_user2uid() of a missing user", start)) {
         ret = EXIT_FAILURE;
      }

      start = sge_get_gmt64();
      rc = sge_group2gid(name, &gid, MAX_NIS_RETRIES);
      if (rc != 1) {
         fprintf(stderr, "sge_group2gid(%s): expected 1, got %d\n", name, rc);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("sge_group2gid() of a missing group", start)) {
         ret = EXIT_FAILURE;
      }
   }

   uid_t unused_uid;
   if (find_unused_uid(&unused_uid)) {
      char user[MAX_STRING_SIZE];
      const u_long64 start = sge_get_gmt64();
      const int rc = sge_uid2user(unused_uid, user, sizeof(user), MAX_NIS_RETRIES);
      if (rc != 1) {
         fprintf(stderr, "sge_uid2user(" uid_t_fmt "): expected 1, got %d\n", unused_uid, rc);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("sge_uid2user() of a missing uid", start)) {
         ret = EXIT_FAILURE;
      }
   } else {
      printf("skipping the check of a missing uid, found no unused uid\n");
   }

   gid_t unused_gid;
   if (find_unused_gid(&unused_gid)) {
      char group[MAX_STRING_SIZE];
      u_long64 start = sge_get_gmt64();
      int rc = sge_gid2group(unused_gid, group, sizeof(group), MAX_NIS_RETRIES);
      if (rc != 1) {
         fprintf(stderr, "sge_gid2group(" gid_t_fmt "): expected 1, got %d\n", unused_gid, rc);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("sge_gid2group() of a missing gid", start)) {
         ret = EXIT_FAILURE;
      }

      gid_t last_gid = 0;
      char *group_name = nullptr;
      start = sge_get_gmt64();
      rc = sge_gid2group(unused_gid, &last_gid, &group_name, MAX_NIS_RETRIES);
      if (rc != 1 || group_name != nullptr) {
         fprintf(stderr, "cached sge_gid2group(" gid_t_fmt "): expected 1, got %d\n", unused_gid,
                 rc);
         ret = EXIT_FAILURE;
      }
      if (!check_lookup_time("cached sge_gid2group() of a missing gid", start)) {
         ret = EXIT_FAILURE;
      }
      sge_free(&group_name);
   } else {
      printf("skipping the check of a missing gid, found no unused gid\n");
   }

   // the current user must still be found
   char user[MAX_STRING_SIZE];
   if (sge_uid2user(getuid(), user, sizeof(user), MAX_NIS_RETRIES) != 0) {
      fprintf(stderr, "sge_uid2user(" uid_t_fmt ") failed for the current user\n", getuid());
      ret = EXIT_FAILURE;
   } else {
      int lookup_error = -1;
      pw = sge_getpwnam_r(user, &pw_entry, buffer, size, &lookup_error);
      if (pw == nullptr || lookup_error != 0 || pw->pw_uid != getuid()) {
         fprintf(stderr, "sge_getpwnam_r(%s) did not find the current user, lookup error %d\n",
                 user, lookup_error);
         ret = EXIT_FAILURE;
      }
   }

   sge_free(&buffer);
   return ret;
}

/**
 * @brief print the groups which ocs_get_groups() returns, in the format of id(1)
 *
 * Without a user it prints one line per variant of ocs_get_groups(): "getgroups: " with the
 * groups of the process and "getgrouplist: " with the groups of the user running the program.
 * With a user it prints only the "getgrouplist: " line for that user, as the groups of the
 * process are those of the user running the program.
 * The lines are written by ocs_id2dstring(), e.g.
 * "getgrouplist: uid=1000(joe) gid=1000(joe) groups=1000(joe), 27(sudo)".
 *
 * @param user the user, nullptr for the user running the program
 * @return EXIT_SUCCESS, or EXIT_FAILURE if the user or the groups could not be resolved
 */
static int print_groups(const char *user) {
   DENTER(TOP_LAYER);
   char user_buf[MAX_STRING_SIZE];
   uid_t uid;
   gid_t gid;
   if (user == nullptr) {
      uid = getuid();
      gid = getgid();
      if (sge_uid2user(uid, user_buf, sizeof(user_buf), MAX_NIS_RETRIES) != 0) {
         fprintf(stderr, "cannot resolve the name of uid " uid_t_fmt "\n", uid);
         DRETURN(EXIT_FAILURE);
      }
   } else {
      if (sge_user2uid(user, &uid, &gid, MAX_NIS_RETRIES) != 0) {
         fprintf(stderr, "cannot resolve user %s\n", user);
         DRETURN(EXIT_FAILURE);
      }
      sge_strlcpy(user_buf, user, sizeof(user_buf));
   }
   char group[MAX_STRING_SIZE];
   if (sge_gid2group(gid, group, sizeof(group), MAX_NIS_RETRIES) != 0) {
      snprintf(group, sizeof(group), gid_t_fmt, gid);
   }

   int ret = EXIT_SUCCESS;
   DSTRING_STATIC(dstr, MAX_STRING_SIZE);
   int amount;
   ocs_grp_elem_t *grp_array = nullptr;

   if (user == nullptr) {
      char error_str[MAX_STRING_SIZE];
      if (ocs_get_groups(&amount, &grp_array, error_str, sizeof(error_str))) {
         ocs_id2dstring(&dstr, uid, user_buf, gid, group, amount, grp_array);
         printf("getgroups: %s", sge_dstring_get_string(&dstr));
      } else {
         fprintf(stderr, "ocs_get_groups(1) failed: %s\n", error_str);
         ret = EXIT_FAILURE;
      }
      sge_free(&grp_array);
   }

   DSTRING_STATIC(error_dstr, MAX_STRING_SIZE);
   if (ocs_get_groups(user_buf, gid, &amount, &grp_array, &error_dstr)) {
      ocs_id2dstring(&dstr, uid, user_buf, gid, group, amount, grp_array);
      printf("getgrouplist: %s", sge_dstring_get_string(&dstr));
   } else {
      fprintf(stderr, "ocs_get_groups(2) failed: %s\n", sge_dstring_get_string(&error_dstr));
      ret = EXIT_FAILURE;
   }
   sge_free(&grp_array);

   DRETURN(ret);
}

/**
 * @brief run the module test, or print the groups
 *
 * Usage: test_uti_uidgid [-groups [user]]
 * Without arguments it runs the module test. With -groups it prints the groups which
 * ocs_get_groups() returns, see print_groups().
 *
 * @param argc number of arguments
 * @param argv the arguments
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_uidgid");
   if (argc > 1) {
      if (strcmp(argv[1], "-groups") != 0 || argc > 3) {
         fprintf(stderr, "usage: %s [-groups [user]]\n", argv[0]);
         return EXIT_FAILURE;
      }
      return print_groups(argc == 3 ? argv[2] : nullptr);
   }

   int ret = check_get_buffer_size();
   if (ret == EXIT_SUCCESS) {
      ret = check_supplementary_groups();
   }
   if (ret == EXIT_SUCCESS) {
      ret = check_missing_entries();
   }
   return ret;
}
