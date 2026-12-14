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
 *  Portions of this code are Copyright 2011 Univa Inc.
 * 
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/*
 *   Parts of the code have been contributed by and are copyright of
 *   Tommy Karlsson <tommy.karlsson@bolero.se>
 */

#include "uti/sge_uidgid.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <pwd.h>
#include <grp.h>
#include <pthread.h>
#include <unistd.h>

#if defined(LINUX)
#  include <sys/syscall.h>
#endif

#ifndef __has_feature
#  define __has_feature(x) 0
#endif
#if defined(LINUX) && (defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer))
#  define OCS_SANITIZER_RESTORE_START_USER
#  include <mutex>
#  include <sys/prctl.h>
#endif

#include "uti/msg_utilib.h"
#include "uti/sge_component.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"

#include "basis_types.h"

#include "msg_common.h"

#define UIDGID_LAYER CULL_LAYER
#define MAX_LINE_LENGTH 10000

enum {
   SGE_MAX_USERGROUP_BUF = 255
};

typedef struct {
   pthread_mutex_t mutex;
   const char *user_name;
   uid_t uid;
   gid_t gid;
   bool initialized;
} admin_user_t;

static admin_user_t admin_user = {PTHREAD_MUTEX_INITIALIZER, nullptr, (uid_t) -1, (gid_t) -1, false};

static void set_admin_user(const char *user_name, uid_t, gid_t);

static int get_admin_user(uid_t *, gid_t *);

#if defined(LINUX)
/// Whether ocs_seteuid() and ocs_setegid() change the ids of the calling thread only, see
/// ocs_uidgid_set_thread_scope(); only Linux can switch the ids of a single thread
static std::atomic_bool thread_scope_ids{false};
#endif

#ifdef OCS_SANITIZER_RESTORE_START_USER
/**
 * @brief Switches the effective user and group id back to root at process exit.
 *
 * Registered with atexit() by restore_start_user_at_exit(). It runs before the leak check of
 * LeakSanitizer, which registers its own handler at process start. A process that runs as
 * root with the effective ids of the admin user can not be attached to with ptrace by the
 * helper thread of the leak check: its real and effective user ids differ, and the change of
 * the effective ids cleared the dumpable flag of the process. The handler makes the ids equal
 * again and sets the flag, which the change of the effective ids clears once more.
 */
static void
switch2start_user_at_exit() {
   if (getuid() == 0 && geteuid() != 0) {
      if (seteuid(0) == 0 && setegid(getgid()) == 0) {
         prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
      }
   }
}
#endif

/**
 * @brief Makes the leak check of LeakSanitizer work in a process started by root.
 *
 * A daemon started by root works with the effective ids of the admin user. When it exits, e.g.
 * the parent process of sge_shadowd or sge_qmaster after daemonizing, the leak check of
 * LeakSanitizer fails with "LeakSanitizer has encountered a fatal error" and exit code 1, see
 * switch2start_user_at_exit(). Builds with AddressSanitizer on Linux register that handler
 * once, all other builds do nothing.
 */
static void
restore_start_user_at_exit() {
#ifdef OCS_SANITIZER_RESTORE_START_USER
   static std::once_flag registered;
   std::call_once(registered, [] {
      atexit(switch2start_user_at_exit);
   });
#endif
}

/**
 * \brief Return true/false if current real user is superuser (root/Administrator).
 *
 * \details
 * Check the real user id to determine if it is the superuser. If so, return
 * true, else return false. This function relies on getuid == 0 for UNIX.
 * Other members of the Administrators group do not have the permission
 * to "su" without password!
 *
 * \return
 * true - root was start user
 * false - otherwise
 */
bool
sge_is_start_user_superuser() {
   DENTER(UIDGID_LAYER);
   bool is_root = (getuid() == SGE_SUPERUSER_UID);
   DRETURN(is_root);
}

/****** uti/uidgid/sge_set_admin_username() ***********************************
*  NAME
*     sge_set_admin_username() -- Set SGE/EE admin user
*
*  SYNOPSIS
*     int sge_set_admin_username(const char *user, char *err_str)
*
*  FUNCTION
*     Set SGE/EE admin user. If 'user' is "none" then use the current
*     uid/gid. Ignore if current user is not root.
*
*  INPUTS
*     const char *user - admin user name
*     char *err_str    - error message
*
*  RESULT
*     int - error state
*         0 - OK
*        -1 - Username does not exist
*        -2 - Admin user was already set
******************************************************************************/
int
sge_set_admin_username(const char *user, char *err_str, size_t err_str_size) {
   DENTER(UIDGID_LAYER);

   // Do only if admin user is not already set!
   uid_t uid;
   gid_t gid;
   if (get_admin_user(&uid, &gid) != ESRCH) {
      DRETURN(-2);
   }
   if (!user || user[0] == '\0') {
      if (err_str) {
         snprintf(err_str, err_str_size, SFNMAX, MSG_POINTER_SETADMINUSERNAMEFAILED);
      }
      DRETURN(-1);
   }

   int ret = 0;
   if (!strcasecmp(user, "none")) {
      set_admin_user("root", getuid(), getgid());
   } else {
      int size = get_pw_buffer_size();
      char *buffer = sge_malloc(size);
      SGE_ASSERT(buffer != nullptr);

      struct passwd pw_struct{};
      struct passwd *admin = sge_getpwnam_r(user, &pw_struct, buffer, size);
      if (admin) {
         set_admin_user(user, admin->pw_uid, admin->pw_gid);
      } else {
         if (err_str)
            snprintf(err_str, err_str_size, MSG_SYSTEM_ADMINUSERNOTEXIST_S, user);
         ret = -1;
      }
      sge_free(&buffer);
   }
   DRETURN(ret);
} /* sge_set_admin_username() */

/**
 * @brief Make the effective id switches of this process apply to the calling thread only
 *
 * On Linux the kernel keeps the credentials per thread, but seteuid() and setegid() of the C library
 * change them in every thread of the process. A switch made by one thread then changes the identity
 * under which all other threads act, e.g. a write of a trace file that switches to root and back
 * resets the euid of a thread that has just switched to root to signal a job or to talk to systemd.
 * With the thread scope enabled, ocs_seteuid(), ocs_setegid(), sge_switch2admin_user() and
 * sge_switch2start_user() change the ids of the calling thread only.
 *
 * Every id switch of the process has to go through those functions once the thread scope is enabled.
 * A seteuid() or setegid() of the C library still applies to all threads and overrides the ids each
 * thread set for itself.
 *
 * @param enable true to switch the ids of the calling thread only, false for the process-wide switch
 * @return true if the requested scope is in effect, false if the platform cannot switch the ids of a
 *         single thread (only Linux can); the switches then stay process-wide
 *
 * @note MT-NOTE: ocs_uidgid_set_thread_scope() is MT safe, but should be called before threads are
 *       started.
 */
bool
ocs_uidgid_set_thread_scope(const bool enable) {
#if defined(LINUX)
   thread_scope_ids = enable;
   return true;
#else
   return !enable;
#endif
}

#if defined(LINUX)
#  if defined(SYS_setresuid32)
/// the setresuid system call with 32 bit ids on platforms which still have the 16 bit one
static constexpr long OCS_SYS_SETRESUID = SYS_setresuid32;
/// the setresgid system call with 32 bit ids on platforms which still have the 16 bit one
static constexpr long OCS_SYS_SETRESGID = SYS_setresgid32;
#  else
/// the setresuid system call
static constexpr long OCS_SYS_SETRESUID = SYS_setresuid;
/// the setresgid system call
static constexpr long OCS_SYS_SETRESGID = SYS_setresgid;
#  endif
#endif

/**
 * @brief Set the effective user id, process-wide or for the calling thread only
 *
 * Calls seteuid(), unless ocs_uidgid_set_thread_scope(true) was called. Then, on Linux, the setresuid
 * system call is made directly instead of through the C library, which changes the effective user id
 * of the calling thread only. The permission rules are the same as for seteuid().
 *
 * @param uid the new effective user id
 * @return 0 on success, -1 on error with errno set
 *
 * @note MT-NOTE: ocs_seteuid() is MT safe
 */
int
ocs_seteuid(const uid_t uid) {
#if defined(LINUX)
   if (thread_scope_ids) {
      constexpr long keep = -1;
      return static_cast<int>(syscall(OCS_SYS_SETRESUID, keep, static_cast<long>(uid), keep));
   }
#endif
   return seteuid(uid);
}

/**
 * @brief Set the effective group id, process-wide or for the calling thread only
 *
 * The group id counterpart of ocs_seteuid().
 *
 * @param gid the new effective group id
 * @return 0 on success, -1 on error with errno set
 *
 * @note MT-NOTE: ocs_setegid() is MT safe
 */
int
ocs_setegid(const gid_t gid) {
#if defined(LINUX)
   if (thread_scope_ids) {
      constexpr long keep = -1;
      return static_cast<int>(syscall(OCS_SYS_SETRESGID, keep, static_cast<long>(gid), keep));
   }
#endif
   return setegid(gid);
}

/**
 * @brief Set euid/egid to admin uid/gid
 *
 * Silently ignore if our uid is not root. Do nothing if our euid/egid is already the admin uid/gid. If the
 * admin user was not set with sge_set_admin_username() the function does not return.
 *
 * @return error state 0 - OK -1 - setegid()/seteuid() fails
 *
 * @note MT-NOTE: sge_switch2admin_user() is MT safe. The switch applies to the whole process, or to the
 *       calling thread only after ocs_uidgid_set_thread_scope(true).
 *
 * @see sge_set_admin_username(), sge_switch2start_user(), sge_run_as_user()
 */
int
sge_switch2admin_user() {
   uid_t uid;
   gid_t gid;
   int ret = 0;

   DENTER(UIDGID_LAYER);
   /*
    * On Windows Vista (and probably later versions) we can't set the effective
    * user ID to somebody else during boot time, because the local Administrator
    * doesn't have his primary group set before booting finished.
    * This problem occurs solely when the execd is started by a RC script
    * during boot time.
    * But we don't need to switch to the UGE admin user anyway, as spooling
    * always has to be done locally, so we can just skip it always.
    */
   if (get_admin_user(&uid, &gid) == ESRCH) {
      CRITICAL(SFNMAX, MSG_SWITCH_USER_NOT_INITIALIZED);
      ocs::TerminationManager::trigger_abort();
   }

   if (!sge_is_start_user_superuser()) {
      DPRINTF(MSG_SWITCH_USER_NOT_ROOT);
      ret = 0;
      goto exit;
   } else {
      if (getegid() != gid) {
         if (ocs_setegid(gid) == -1) {
            DTRACE;
            ret = -1;
            goto exit;
         }
      }

      if (geteuid() != uid) {
         if (ocs_seteuid(uid) == -1) {
            DTRACE;
            ret = -1;
            goto exit;
         }
      }
      restore_start_user_at_exit();
   }

   // update component
   component_set_current_user_type(COMPONENT_ADMIN_USER);

   exit:
DPRINTF("uid=%ld; gid=%ld; euid=%ld; egid=%ld auid=%ld; agid=%ld\n", (long) getuid(), (long) getgid(),
        (long) geteuid(), (long) getegid(), (long) uid, (long) gid);
   DRETURN(ret);
} /* sge_switch_2admin_user() */

/**
 * @brief Set euid/egid to start uid/gid
 *
 * Set euid/egid to the uid/gid of the user who started the application. If our euid/egid is already the start
 * uid/gid nothing is done. If the admin user was not set with sge_set_admin_username() the function does not
 * return.
 *
 * @return error state 0 - OK -1 - setegid()/seteuid() fails
 *
 * @note MT-NOTE: sge_switch2start_user() is MT safe. The switch applies to the whole process, or to the
 *       calling thread only after ocs_uidgid_set_thread_scope(true).
 *
 * @see sge_switch2admin_user(), sge_set_admin_username(), sge_run_as_user()
 */
int
sge_switch2start_user() {
   uid_t uid, start_uid;
   gid_t gid, start_gid;
   int ret = 0;

   DENTER(UIDGID_LAYER);
   /*
    * On Windows Vista (and probably later versions) we can't set the effective
    * user ID to somebody else during boot time, because the local Administrator
    * doesn't have his primary group set before booting finished.
    * This problem occurs solely when the execd is started by a RC script
    * during boot time.
    * But we don't need to switch to the UGE admin user anyway, as spooling
    * always has to be done locally, so we can just skip it always.
    */

   if (get_admin_user(&uid, &gid) == ESRCH) {
      CRITICAL(SFNMAX, MSG_SWITCH_USER_NOT_INITIALIZED);
      ocs::TerminationManager::trigger_abort();
   }

   start_uid = getuid();
   start_gid = getgid();

   if (!sge_is_start_user_superuser()) {
      DPRINTF(MSG_SWITCH_USER_NOT_ROOT);
      ret = 0;
      goto exit;
   } else {
      if (start_gid != getegid()) {
         if (ocs_setegid(start_gid) == -1) {
            DTRACE;
            ret = -1;
            goto exit;
         }
      }
      if (start_uid != geteuid()) {
         if (ocs_seteuid(start_uid) == -1) {
            DTRACE;
            ret = -1;
            goto exit;
         }
      }
   }

   // update component
   component_set_current_user_type(COMPONENT_START_USER);

exit:
   DPRINTF("uid=%ld; gid=%ld; euid=%ld; egid=%ld auid=%ld; agid=%ld\n", (long) getuid(), (long) getgid(),
      (long) geteuid(), (long) getegid(), (long) uid, (long) gid);
   DRETURN(ret);
} /* sge_switch2start_user() */

/** @brief Size up to which the buffer of a passwd or group lookup is grown on ERANGE. */
static constexpr size_t UIDGID_MAX_LOOKUP_BUFFER_SIZE = 16 * 1024 * 1024;

/**
 * @brief Check whether a return code of getpw*_r() or getgr*_r() means "entry not found".
 *
 * POSIX reports a missing entry as return code 0 with a null result. Some platforms return
 * ENOENT, ESRCH, EBADF or EPERM instead (see the getpwnam_r() man page). All other return
 * codes are errors of the lookup itself, e.g. an unreachable NIS or LDAP server.
 *
 * @param rc return code of the lookup function
 * @return true if rc means that the entry does not exist, false if the lookup failed
 */
static bool
uidgid_is_not_found(const int rc) {
   return rc == 0 || rc == ENOENT || rc == ESRCH || rc == EBADF || rc == EPERM;
}

/**
 * @brief Run a passwd or group lookup and retry it on lookup errors only.
 *
 * Calls 'lookup' until it finds the entry, reports that the entry does not exist, or failed
 * 'attempts' times. Between two failed attempts it waits one second. A missing entry is
 * not retried. If the buffer is too small (ERANGE) and 'may_grow' is true, the buffer is
 * enlarged and the lookup is repeated without counting an attempt. With a fixed buffer,
 * ERANGE is returned at once.
 *
 * @tparam T          struct passwd or struct group
 * @tparam F          callable int(char *buffer, size_t size, T **result) wrapping
 *                    getpw*_r() or getgr*_r()
 * @param lookup      the lookup
 * @param buffer      buffer for the lookup, reallocated when it is grown
 * @param buffer_size size of 'buffer' in bytes, updated when it is grown
 * @param may_grow    true if 'buffer' was allocated with sge_malloc() and may be reallocated
 * @param attempts    maximum number of attempts on lookup errors, values < 1 mean 1
 * @param result      receives the entry, or nullptr if it does not exist or the lookup failed
 * @return 0 if the entry was found or does not exist, else the error code of the last attempt
 * @note MT-NOTE: uidgid_lookup() is MT safe if 'lookup' is MT safe.
 */
template<typename T, typename F>
static int
uidgid_lookup(F lookup, char **buffer, size_t *buffer_size, const bool may_grow, const int attempts,
              T **result) {
   DENTER(UIDGID_LAYER);

   int failed_attempts = 0;
   while (true) {
      *result = nullptr;
      const int rc = lookup(*buffer, *buffer_size, result);
      if (rc == 0 && *result != nullptr) {
         DRETURN(0);
      }
      *result = nullptr;
      if (uidgid_is_not_found(rc)) {
         DRETURN(0);
      }
      if (rc == ERANGE && may_grow && *buffer_size > 0 &&
          *buffer_size < UIDGID_MAX_LOOKUP_BUFFER_SIZE) {
         *buffer_size *= 2;
         *buffer = static_cast<char *>(sge_realloc(*buffer, *buffer_size, 1));
         continue;
      }
      failed_attempts++;
      DPRINTF("lookup attempt %d failed: %d\n", failed_attempts, rc);
      if (rc == ERANGE || failed_attempts >= attempts) {
         DRETURN(rc);
      }
      sleep(1);
   }
}

/**
 * @brief Resolve a user name to its uid and primary gid.
 *
 * The lookup is retried on errors of the name service, e.g. NIS or LDAP not reachable,
 * but not when the user does not exist. A failed lookup is logged.
 *
 * @param user    user name
 * @param puid    receives the uid, may be nullptr
 * @param pgid    receives the primary gid, may be nullptr
 * @param retries maximum number of lookup attempts on name service errors
 * @return 0 on success, 1 if the user does not exist, 2 if the lookup failed
 * @note MT-NOTE: sge_user2uid() is MT safe.
 */
int
sge_user2uid(const char *user, uid_t *puid, gid_t *pgid, const int retries) {
   DENTER(UIDGID_LAYER);

   size_t size = get_pw_buffer_size();
   char *buffer = sge_malloc(size);
   SGE_ASSERT(buffer != nullptr);

   struct passwd pw_entry{};
   struct passwd *pw = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t sz, struct passwd **res) {
      return getpwnam_r(user, &pw_entry, buf, sz, res);
   }, &buffer, &size, true, retries, &pw);

   int ret = 0;
   if (rc != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      char log_name[OCS_LOG_SAFE_NAME_SIZE];
      ERROR(MSG_UIDGID_GETPWNAMFAILED_SS, ocs_log_safe_name(log_name, sizeof(log_name), user, strlen(user)),
            sge_strerror(rc, &dstr_error));
      ret = 2;
   } else if (pw == nullptr) {
      ret = 1;
   } else {
      if (puid != nullptr) {
         *puid = pw->pw_uid;
      }
      if (pgid != nullptr) {
         *pgid = pw->pw_gid;
      }
   }

   sge_free(&buffer);
   DRETURN(ret);
}

/**
 * @brief Resolve a group name to its gid.
 *
 * The lookup is retried on errors of the name service, e.g. NIS or LDAP not reachable,
 * but not when the group does not exist. A failed lookup is logged.
 *
 * @param gname   group name
 * @param gidp    receives the gid, may be nullptr
 * @param retries maximum number of lookup attempts on name service errors
 * @return 0 on success, 1 if the group does not exist, 2 if the lookup failed
 * @note MT-NOTE: sge_group2gid() is MT safe.
 */
int
sge_group2gid(const char *gname, gid_t *gidp, const int retries) {
   DENTER(UIDGID_LAYER);

   size_t size = get_group_buffer_size();
   char *buffer = sge_malloc(size);
   SGE_ASSERT(buffer != nullptr);

   struct group gr_entry{};
   struct group *gr = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t sz, struct group **res) {
      return getgrnam_r(gname, &gr_entry, buf, sz, res);
   }, &buffer, &size, true, retries, &gr);

   int ret = 0;
   if (rc != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      char log_name[OCS_LOG_SAFE_NAME_SIZE];
      ERROR(MSG_UIDGID_GETGRNAMFAILED_SS, ocs_log_safe_name(log_name, sizeof(log_name), gname, strlen(gname)),
            sge_strerror(rc, &dstr_error));
      ret = 2;
   } else if (gr == nullptr) {
      ret = 1;
   } else if (gidp != nullptr) {
      *gidp = gr->gr_gid;
   }

   sge_free(&buffer);
   DRETURN(ret);
}

/**
 * @brief Resolve a uid to the user name.
 *
 * The lookup is retried on errors of the name service, e.g. NIS or LDAP not reachable,
 * but not when the uid does not exist. Both cases are logged.
 *
 * @param uid     user id
 * @param dst     receives the user name, may be nullptr to only check that the uid resolves
 * @param sz      size of 'dst' in bytes
 * @param retries maximum number of lookup attempts on name service errors
 * @return 0 on success, 1 if the uid does not exist, 2 if the lookup failed
 * @note MT-NOTE: sge_uid2user() is MT safe.
 */
int
sge_uid2user(const uid_t uid, char *dst, const size_t sz, const int retries) {
   DENTER(UIDGID_LAYER);

   size_t size = get_pw_buffer_size();
   char *buffer = sge_malloc(size);
   SGE_ASSERT(buffer != nullptr);

   struct passwd pw_entry{};
   struct passwd *pw = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t bsz, struct passwd **res) {
      return getpwuid_r(uid, &pw_entry, buf, bsz, res);
   }, &buffer, &size, true, retries, &pw);

   int ret = 0;
   if (rc != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      ERROR(MSG_UIDGID_GETPWUIDFAILED_uS, uid, sge_strerror(rc, &dstr_error));
      ret = 2;
   } else if (pw == nullptr) {
      ERROR(MSG_UIDGID_UIDUNKNOWN_u, uid);
      ret = 1;
   } else if (dst != nullptr) {
      sge_strlcpy(dst, pw->pw_name, sz);
   }

   sge_free(&buffer);
   DRETURN(ret);
}

/**
 * @brief Resolve a gid to the group name.
 *
 * The lookup is retried on errors of the name service, e.g. NIS or LDAP not reachable,
 * but not when the gid does not exist. A failed lookup is logged by sge_getgrgid_r().
 *
 * @param gid     group id
 * @param dst     receives the group name, may be nullptr to only check that the gid resolves
 * @param sz      size of 'dst' in bytes
 * @param retries maximum number of lookup attempts on name service errors
 * @return 0 on success, 1 if the gid does not exist, 2 if the lookup failed
 * @note MT-NOTE: sge_gid2group() is MT safe.
 */
int
sge_gid2group(const gid_t gid, char *dst, const size_t sz, const int retries) {
   DENTER(UIDGID_LAYER);

   size_t size = get_group_buffer_size();
   char *buf = sge_malloc(size);
   SGE_ASSERT(buf != nullptr);

   struct group gr_entry{};
   int lookup_error = 0;
   const struct group *gr = sge_getgrgid_r(gid, &gr_entry, &buf, &size, retries, &lookup_error);

   int ret = 0;
   if (gr == nullptr) {
      ret = lookup_error != 0 ? 2 : 1;
   } else if (dst != nullptr) {
      sge_strlcpy(dst, gr->gr_name, sz);
   }

   sge_free(&buf);
   DRETURN(ret);
}

/**
 * @brief Resolve a gid to the group name and cache the result.
 *
 * Looks up the group only if no name is cached yet or 'gid' differs from the gid of the
 * cached name. The lookup is retried on errors of the name service, but not when the gid
 * does not exist. A failed lookup is logged by sge_getgrgid_r().
 *
 * @param gid          group id
 * @param last_gid     gid of the cached group name, updated on success
 * @param group_name_p cached group name, replaced on success
 * @param retries      maximum number of lookup attempts on name service errors
 * @return 0 on success, 1 on invalid parameters or if the gid does not exist,
 *         2 if the lookup failed
 * @note MT-NOTE: sge_gid2group() is MT safe.
 */
int
sge_gid2group(const gid_t gid, gid_t *last_gid, char **group_name_p, const int retries) {
   DENTER(UIDGID_LAYER);

   if (group_name_p == nullptr || last_gid == nullptr) {
      DRETURN(1);
   }

   if (*group_name_p == nullptr || *last_gid != gid) {
      size_t size = get_group_buffer_size();
      char *buf = sge_malloc(size);
      SGE_ASSERT(buf != nullptr);

      struct group gr_entry{};
      int lookup_error = 0;
      const struct group *gr = sge_getgrgid_r(gid, &gr_entry, &buf, &size, retries, &lookup_error);
      if (gr == nullptr) {
         sge_free(&buf);
         DRETURN(lookup_error != 0 ? 2 : 1);
      }

      /* cache group name */
      *group_name_p = sge_strdup(*group_name_p, gr->gr_name);
      *last_gid = gid;

      sge_free(&buf);
   }
   DRETURN(0);
}

/****** uti/uidgid/get_pw_buffer_size() ****************************************
*  NAME
*     get_pw_buffer_size() -- get the buffer size required for getpw*_r
*
*  SYNOPSIS
*     int get_pw_buffer_size() 
*
*  FUNCTION
*     Returns the buffer size required for functions like getpwnam_r.
*     It can either be retrieved via sysconf, or a bit (20k) buffer
*     size is taken.
*
*  RESULT
*     int - buffer size in bytes
*
*  NOTES
*     MT-NOTE: get_pw_buffer_size() is MT safe 
*
*  SEE ALSO
*     uti/uidgid/get_group_buffer_size()
*******************************************************************************/
int
get_pw_buffer_size() {
   static const int buf_size = 20480;

   int sz = buf_size;

#ifdef _SC_GETPW_R_SIZE_MAX
   if ((sz = (int) sysconf(_SC_GETPW_R_SIZE_MAX)) == -1) {
      sz = buf_size;
   } else {
      sz = MAX(sz, buf_size);
   }
#endif

   return sz;
}

/**
 * @brief Directory to read the user's `.sge_*` files from, if it was overridden
 *
 * The submit clients read their per user defaults - `.sge_request`, `.sge_aliases`,
 * `.sge_qstat` and the rest - from the home directory of the passwd entry. That
 * directory belongs to the operating system user, not to a cluster, so several
 * clusters run by the same user share one set of those files. A test that writes
 * them therefore changes the behaviour of every other cluster of that user for as
 * long as it runs, which is why the testsuite could not run such tests in parallel
 * (CS-707).
 *
 * `SGE_TEST_USER_HOME_DIR` names a directory to read them from instead, so each
 * cluster of a parallel test run can be given one of its own. It changes where the
 * files are looked up, nothing else: `$HOME` itself, the home directory a job runs
 * in and everything else derived from the passwd entry are untouched.
 *
 * This is test instrumentation in the sense of `SGE_TEST_DELAY_SCHEDULING` and
 * `SGE_TEST_SOCKET_BIND`, not a supported way to relocate the files.
 *
 * @return the override, or nullptr when it is unset or empty
 *
 * @note MT-NOTE: sge_get_user_home_override() is MT safe
 */
const char *
sge_get_user_home_override() {
   const char *dir = getenv("SGE_TEST_USER_HOME_DIR");

   if (dir != nullptr && dir[0] != '\0') {
      return dir;
   }
   return nullptr;
}

/****** uti/uidgid/get_group_buffer_size() ****************************************
*  NAME
*     get_group_buffer_size() -- get the buffer size required for getgr*_r
*
*  SYNOPSIS
*     int get_group_buffer_size()
*
*  FUNCTION
*     Returns the buffer size required for functions like getgrnam_r.
*     It can either be retrieved via sysconf, or a bit (20k) buffer
*     size is taken.
*
*  RESULT
*     int - buffer size in bytes
*
*  NOTES
*     MT-NOTE: get_group_buffer_size() is MT safe
*
*  SEE ALSO
*     uti/uidgid/get_pw_buffer_size()
*******************************************************************************/
int
get_group_buffer_size() {
   enum {
      buf_size = 20480
   };  /* default is 20 KB */

   int sz = buf_size;

#ifdef _SC_GETGR_R_SIZE_MAX
   if ((sz = (int) sysconf(_SC_GETGR_R_SIZE_MAX)) == -1) {
      sz = buf_size;
   } else {
      sz = MAX(sz, buf_size);
   }
#endif

   return sz;
}

/****** uti/uidgid/sge_set_uid_gid_addgrp() ***********************************
*  NAME
*     sge_set_uid_gid_addgrp() -- Set uid and gid of calling process
*
*  SYNOPSIS
*     int sge_set_uid_gid_addgrp(const char *user, 
*                                const char *intermediate_user,
*                                int min_gid, int min_uid, int add_grp,
*                                char *err_str, int use_qsub_gid, 
*                                gid_t qsub_gid)
*
*  FUNCTION
*     Set uid and gid of calling process. This can be done only by root.
*
*  INPUTS
*     const char *user              - ???
*     const char *intermediate_user - ???
*     int min_gid                   - ???
*     int min_uid                   - ???
*     int add_grp                   - ???
*     char *err_str                 - ???
*     int use_qsub_gid              - ???
*     gid_t qsub_gid                - ???
*     bool skip_silently            - skip silently when add_grp could not 
*                                     be added due to NGROUP_MAX limit
*
*  NOTES
*     MT-NOTE: sge_set_uid_gid_addgrp() is MT safe
*
*     TODO: This function needs to be rewritten from scratch! It calls
*     'initgroups()' which is not part of POSIX. The call to 'initgroups()'
*     shall be replaced by a combination of 'getgroups()/getegid()/setgid()'.
*      
*     This function is used by 'shepherd' only anyway. Hence it shall be
*     considered to move it from 'libuti' to 'shepherd'.
* 
*  RESULT
*     int - error state
*         0 - OK
*        -1 - we can't switch to user since we are not root
*         1 - we can't switch to user or we can't set add_grp
*         4 - switch to user failed, likely wrong password for this user
******************************************************************************/
static int
_sge_set_uid_gid_addgrp(const char *user, const char *intermediate_user, gid_t min_gid, uid_t min_uid, gid_t add_grp,
                        char *err_str, size_t err_str_size, int use_qsub_gid, gid_t qsub_gid, char *buffer, int size, bool skip_silently) {
   int status;
   struct passwd *pw;
   struct passwd pw_struct;
   gid_t old_grp_id;

   sge_switch2start_user();

   if (!sge_is_start_user_superuser()) {
      snprintf(err_str, err_str_size, SFNMAX, MSG_SYSTEM_CHANGEUIDORGIDFAILED);
      return -1;
   }

   if (intermediate_user) {
      user = intermediate_user;
   }

   int lookup_error = 0;
   pw = sge_getpwnam_r(user, &pw_struct, buffer, size, &lookup_error);
   if (pw == nullptr) {
      if (lookup_error != 0) {
         DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
         snprintf(err_str, err_str_size, MSG_UIDGID_GETPWNAMFAILED_SS, user,
                  sge_strerror(lookup_error, &dstr_error));
      } else {
         snprintf(err_str, err_str_size, MSG_SYSTEM_USERDOESNOTEXIST_S, user);
      }
      return 1;
   }

   /*
    * preserve the old primary gid for initgroups()
    * see cr 6590010
    */
   old_grp_id = pw->pw_gid;

   /*
    *  Should we use the primary group of qsub host? (qsub_gid)
    */
   if (use_qsub_gid) {
      pw->pw_gid = qsub_gid;
   }

   if (!intermediate_user) {
      /*
       *  It should not be necessary to set min_gid/min_uid to 0
       *  for being able to run prolog/epilog/pe_start/pe_stop
       *  as root
       */
      if (pw->pw_gid < min_gid) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_GIDLESSTHANMINIMUM_Sgg, user, pw->pw_gid, min_gid);
         return 1;
      }
      if (setgid(pw->pw_gid)) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_SETGIDFAILED_g, pw->pw_gid);
         return 1;
      }
   } else {
      if (setegid(pw->pw_gid)) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_SETEGIDFAILED_g, pw->pw_gid);
         return 1;
      }
   }

   status = initgroups(pw->pw_name, old_grp_id);

   /* Why am I doing it this way?  Good question,
      an even better question would be why vendors
      can't get their act together on what is returned,
      at least get it right in the man pages!
      on error heres what I get:
      (subject to change with OS releases)
      OS      return       errno
      SUNOS  -1            1
      SOLARIS-1
      UGH!!!
    */

   if (status) {
      snprintf(err_str, err_str_size, MSG_SYSTEM_INITGROUPSFAILED_I, status);
      return 1;
   }

#if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(DARWIN)
   /* add Additional group id to current list of groups */
   if (add_grp != 0) {
      if (sge_add_group(add_grp, err_str, err_str_size, skip_silently) == -1) {
         return 5;
      }
   }
#endif

   if (!intermediate_user) {
      if (pw->pw_uid < min_uid) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_UIDLESSTHANMINIMUM_Suu, user, pw->pw_uid, min_uid);
         return 1;
      }

      if (use_qsub_gid) {
         if (setgid(pw->pw_gid)) {
            snprintf(err_str, err_str_size, MSG_SYSTEM_SETGIDFAILED_g, pw->pw_gid);
            return 1;
         }
      }
      if (setuid(pw->pw_uid)) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_SETUIDFAILED_u, pw->pw_uid);
         return 1;
      }
   } else {
      if (use_qsub_gid) {
         if (setgid(pw->pw_gid)) {
            snprintf(err_str, err_str_size, MSG_SYSTEM_SETGIDFAILED_g, pw->pw_gid);
            return 1;
         }
      }

      if (seteuid(pw->pw_uid)) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_SETEUIDFAILED_u, pw->pw_uid);
         return 1;
      }
   }

   return 0;
}

int sge_set_uid_gid_addgrp(const char *user, const char *intermediate_user,
                           int min_gid, int min_uid, int add_grp, char *err_str, size_t err_str_size,
                           int use_qsub_gid, gid_t qsub_gid, bool skip_silently) {
   int size = get_pw_buffer_size();
   char *buffer = sge_malloc(size);
   SGE_ASSERT(buffer != nullptr);
   int ret = _sge_set_uid_gid_addgrp(user, intermediate_user, min_gid, min_uid, add_grp, err_str, err_str_size, use_qsub_gid,
                                     qsub_gid, buffer, size, skip_silently);
   sge_free(&buffer);
   return ret;
}


/****** uti/uidgid/sge_add_group() ********************************************
*  NAME
*     sge_add_group() -- Add a gid to the list of additional group ids
*
*  SYNOPSIS
*     int sge_add_group(gid_t add_grp_id, char *err_str)
*
*  FUNCTION
*     Add a gid to the list of additional group ids. If 'add_grp_id' 
*     is 0 don't add value to group id list (but return successfully).
*     If an error occurs, a descriptive string will be written to 
*     err_str.
*
*  INPUTS
*     gid_t add_grp_id   - new gid
*     char *err_str      - if points to a valid string buffer
*                          error descriptions 
*                          will be written here
*     bool skip_silently - skip silently if setting the group is skipped
*                          because this would exceed the NGROUPS_MAX limit.
*
*  NOTE
*     MT-NOTE: sge_add_group() is MT safe
*
*  RESULT
*     int - error state
*         0 - Success
*        -1 - Error
******************************************************************************/
int
sge_add_group(gid_t add_grp_id, char *err_str, size_t err_str_size, bool skip_silently) {
   u_long32 max_groups;
   gid_t *list;
   int groups;

   if (err_str != nullptr) {
      err_str[0] = 0;
   }

   if (add_grp_id == 0) {
      return 0;
   }

   max_groups = sge_sysconf(SGE_SYSCONF_NGROUPS_MAX);
   if (max_groups <= 0) {
      if (err_str != nullptr) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS, getuid(), geteuid(), MSG_SYSTEM_INVALID_NGROUPS_MAX);
      }
      return -1;
   }

/*
 * INSURE detects a WRITE_OVERFLOW when getgroups was invoked (LINUX).
 * Is this a bug in the kernel or in INSURE?
 */
#if defined(LINUX)
   list = (gid_t *) sge_malloc(2 * max_groups * sizeof(gid_t));
#else
   list = (gid_t *) sge_malloc(max_groups * sizeof(gid_t));
#endif
   if (list == nullptr) {
      if (err_str != nullptr) {
         int error = errno;
         snprintf(err_str, err_str_size, MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS, getuid(), geteuid(), strerror(error));
      }
      return -1;
   }

   groups = getgroups(max_groups, list);
   if (groups == -1) {
      if (err_str != nullptr) {
         int error = errno;
         snprintf(err_str, err_str_size, MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS, getuid(), geteuid(), strerror(error));
      }
      sge_free(&list);
      return -1;
   }

   if (groups < (int) max_groups) {
      list[groups] = add_grp_id;
      groups++;
      groups = setgroups(groups, list);
      if (groups == -1) {
         if (err_str != nullptr) {
            int error = errno;
            snprintf(err_str, err_str_size, MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS, getuid(), geteuid(), strerror(error));
         }
         sge_free(&list);
         return -1;
      }
   } else if (!skip_silently) {
      if (err_str != nullptr) {
         snprintf(err_str, err_str_size, MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS, getuid(), geteuid(), MSG_SYSTEM_USER_HAS_TOO_MANY_GIDS);
      }
      sge_free(&list);
      return -1;
   } else {
      sge_free(&list);
      return 0;
   }
   sge_free(&list);
   return 0;
}

/**
 * @brief Return the password file entry for a user name.
 *
 * Wrapper for getpwnam_r(). The lookup is retried up to MAX_NIS_RETRIES times, one second
 * apart, on errors of the name service, e.g. NIS or LDAP not reachable, but not when the
 * user does not exist. A failed lookup is logged with the user name and the error.
 *
 * @param name         user name
 * @param pw           receives the entry
 * @param buffer       memory referenced by 'pw'
 * @param bufsize      size of 'buffer' in bytes
 * @param lookup_error if not nullptr, receives 0 if the user was found or does not exist,
 *                     else the error code of the failed lookup
 * @return the entry, or nullptr if the user does not exist or the lookup failed
 * @note MT-NOTE: sge_getpwnam_r() is MT safe.
 */
struct passwd *
sge_getpwnam_r(const char *name, struct passwd *pw, char *buffer, size_t bufsize,
               int *lookup_error) {
   DENTER(UIDGID_LAYER);

   struct passwd *res = nullptr;
   int rc = 0;
   if (name != nullptr) {
      rc = uidgid_lookup([&](char *buf, const size_t sz, struct passwd **result) {
         return getpwnam_r(name, pw, buf, sz, result);
      }, &buffer, &bufsize, false, MAX_NIS_RETRIES, &res);
   }

   if (rc != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      char log_name[OCS_LOG_SAFE_NAME_SIZE];
      ERROR(MSG_UIDGID_GETPWNAMFAILED_SS, ocs_log_safe_name(log_name, sizeof(log_name), name, strlen(name)),
            sge_strerror(rc, &dstr_error));
   }

   /* sometime on failure struct is non nullptr but name is empty */
   if (res != nullptr && res->pw_name == nullptr) {
      res = nullptr;
   }

   if (lookup_error != nullptr) {
      *lookup_error = rc;
   }
   DRETURN(res);
}

/**
 * @brief Look up the passwd entry of a uid, without logging
 *
 * The lookup is retried after a second on errors of the name service, e.g. NIS or LDAP not reachable, up to
 * @p retries attempts; a uid without entry returns at once. A buffer that is too small is enlarged. Nothing is
 * logged, so the function can be called where a log call would deadlock, under the component mutex (CS-3499).
 *
 * @param uid          the user id
 * @param pw           the structure that receives the entry
 * @param buffer       memory referenced by @p pw, allocated with sge_malloc() if *buffer is nullptr and reallocated
 *                     if it is too small; the caller frees it
 * @param buffer_size  size of '*buffer' in bytes, updated with it
 * @param retries      maximum number of lookup attempts on name service errors
 * @param lookup_error if not nullptr, receives 0 if the uid was found or has no entry, else the error code of the
 *                     failed lookup
 * @return @p pw filled in, or nullptr if the uid has no entry or the lookup failed
 *
 * @note MT-NOTE: ocs_getpwuid_r() is MT safe
 */
struct passwd *
ocs_getpwuid_r(const uid_t uid, struct passwd *pw, char **buffer, size_t *buffer_size, const int retries,
               int *lookup_error) {
   DENTER(UIDGID_LAYER);

   if (*buffer == nullptr || *buffer_size == 0) {
      sge_free(buffer);
      *buffer_size = get_pw_buffer_size();
      *buffer = static_cast<char *>(sge_malloc(*buffer_size));
   }

   struct passwd *res = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t sz, struct passwd **result) {
      return getpwuid_r(uid, pw, buf, sz, result);
   }, buffer, buffer_size, true, retries, &res);

   if (lookup_error != nullptr) {
      *lookup_error = rc;
   }
   DRETURN(res);
}

/**
 * @brief Look up the group entry of a gid, without logging
 *
 * As sge_getgrgid_r(), but nothing is logged, so the function can be called where a log call would deadlock, under
 * the component mutex (CS-3499), and an entry with an empty name is returned as it is.
 *
 * @param gid          the group id
 * @param gr           the structure that receives the entry
 * @param buffer       memory referenced by @p gr, allocated with sge_malloc() if *buffer is nullptr and reallocated
 *                     if it is too small; the caller frees it
 * @param buffer_size  size of '*buffer' in bytes, updated with it
 * @param retries      maximum number of lookup attempts on name service errors
 * @param lookup_error if not nullptr, receives 0 if the gid was found or has no entry, else the error code of the
 *                     failed lookup
 * @return @p gr filled in, or nullptr if the gid has no entry or the lookup failed
 *
 * @note MT-NOTE: ocs_getgrgid_r() is MT safe
 */
struct group *
ocs_getgrgid_r(const gid_t gid, struct group *gr, char **buffer, size_t *buffer_size, const int retries,
               int *lookup_error) {
   DENTER(UIDGID_LAYER);

   if (*buffer == nullptr || *buffer_size == 0) {
      sge_free(buffer);
      *buffer_size = get_group_buffer_size();
      *buffer = static_cast<char *>(sge_malloc(*buffer_size));
   }

   struct group *res = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t sz, struct group **result) {
      return getgrgid_r(gid, gr, buf, sz, result);
   }, buffer, buffer_size, true, retries, &res);

   if (lookup_error != nullptr) {
      *lookup_error = rc;
   }
   DRETURN(res);
}

/**
 * @brief Return group information for a given group ID.
 *
 * Wrapper for getgrgid_r(). The lookup is retried on errors of the name service, e.g. NIS
 * or LDAP not reachable, but not when the group does not exist. A buffer that is too small
 * is enlarged. A failed lookup is logged with the gid and the error.
 *
 * @param gid          group ID
 * @param pg           receives the entry
 * @param buffer       memory referenced by 'pg', allocated if *buffer is nullptr and
 *                     reallocated if it is too small
 * @param buffer_size  size of '*buffer' in bytes
 * @param retries      maximum number of lookup attempts on name service errors
 * @param lookup_error if not nullptr, receives 0 if the group was found or does not exist,
 *                     else the error code of the failed lookup
 * @return the entry, or nullptr if the group does not exist or the lookup failed
 * @note MT-NOTE: sge_getgrgid_r() is MT safe.
 */
struct group *
sge_getgrgid_r(gid_t gid, struct group *pg, char **buffer, size_t *buffer_size, int retries,
               int *lookup_error) {
   DENTER(UIDGID_LAYER);

   if (lookup_error != nullptr) {
      *lookup_error = 0;
   }

   // validate pointer parameter
   if (buffer == nullptr || buffer_size == nullptr) {
      DRETURN(nullptr);
   }

   // ensure that buffers are allocated
   if (*buffer == nullptr || *buffer_size == 0) {
      sge_free(buffer);
      *buffer_size = get_group_buffer_size();
      *buffer = static_cast<char *>(sge_malloc(*buffer_size));
      SGE_ASSERT(*buffer != nullptr);
   }

   struct group *res = nullptr;
   const int rc = uidgid_lookup([&](char *buf, const size_t sz, struct group **result) {
      return getgrgid_r(gid, pg, buf, sz, result);
   }, buffer, buffer_size, true, retries, &res);

   if (rc != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      ERROR(MSG_UIDGID_GETGRGIDFAILED_gS, gid, sge_strerror(rc, &dstr_error));
   }

   // Check the result (pointer and empty string)
   if (res != nullptr && (res->gr_name == nullptr || res->gr_name[0] == '\0')) {
      res = nullptr;
   }

   if (lookup_error != nullptr) {
      *lookup_error = rc;
   }
   DRETURN(res);
}

/****** uti/uidgid/sge_is_user_superuser() *************************************
*  NAME
*     sge_is_user_superuser() -- check if provided user is the superuser
*
*  SYNOPSIS
*     bool sge_is_user_superuser(const char *name); 
*
*  FUNCTION
*     Checks platform indepently if the provided user is the superuser.  
*
*  INPUTS
*     const char *name - name of the user to check
*
*  RESULT
*     bool - true if it is the superuser,
*            false if not.
*
*  NOTES
*     MT-NOTE: sge_is_user_superuser() is MT safe. 
*
*******************************************************************************/
bool
sge_is_user_superuser(const char *name) {
   return (strcmp(name, "root") == 0);
}

/****** uti/uidgid/set_admin_user() ********************************************
*  NAME
*     set_admin_user() -- Set user and group id of admin user. 
*
*  SYNOPSIS
*     static void set_admin_user(uid_t theUID, gid_t theGID) 
*
*  FUNCTION
*     Set user and group id of admin user. 
*
*  INPUTS
*     uid_t theUID - user id of admin user 
*     gid_t theGID - group id of admin user 
*
*  RESULT
*     static void - none
*
*  NOTES
*     MT-NOTE: set_admin_user() is MT safe. 
*
*******************************************************************************/
static void
set_admin_user(const char *user_name, uid_t theUID, gid_t theGID) {
   DENTER(UIDGID_LAYER);

   sge_mutex_lock("admin_user_mutex", __func__, __LINE__, &admin_user.mutex);
   admin_user.user_name = user_name;
   admin_user.uid = theUID;
   admin_user.gid = theGID;
   admin_user.initialized = true;
   sge_mutex_unlock("admin_user_mutex", __func__, __LINE__, &admin_user.mutex);

   DPRINTF("auid=%ld; agid=%ld\n", (long) theUID, (long) theGID);

   DRETURN_VOID;
} /* set_admin_user() */

/****** uti/uidgid/get_admin_user() ********************************************
*  NAME
*     get_admin_user() -- Get user and group id of admin user.
*
*  SYNOPSIS
*     static int get_admin_user(uid_t* theUID, gid_t* theGID) 
*
*  FUNCTION
*     Get user and group id of admin user. 'theUID' and 'theGID' will contain
*     the user and group id respectively, upon successful completion.
*
*     If the admin user has not been set by a call to 'set_admin_user()'
*     previously, an error is returned. In case of an error, the locations
*     pointed to by 'theUID' and 'theGID' remain unchanged.
*
*  OUTPUTS
*     uid_t* theUID - pointer to user id storage.
*     gid_t* theGID - pointer to group id storage.
*
*  RESULT
*     int - Returns ESRCH, if no admin user has been initialized. 
*
*  EXAMPLE
*
*     uid_t uid;
*     gid_t gid;
*
*     if (get_admin_user(&uid, &gid) == ESRCH) {
*        printf("error: no admin user\n");
*     } else {
*        printf("uid = %d, gid =%d\n", (int)uid, (int)gid);
*     }
*       
*  NOTES
*     MT-NOTE: get_admin_user() is MT safe.
*
*******************************************************************************/
static int
get_admin_user(uid_t *theUID, gid_t *theGID) {
   DENTER(UIDGID_LAYER);

   sge_mutex_lock("admin_user_mutex", __func__, __LINE__, &admin_user.mutex);
   uid_t uid = admin_user.uid;
   gid_t gid = admin_user.gid;
   bool init = admin_user.initialized;
   sge_mutex_unlock("admin_user_mutex", __func__, __LINE__, &admin_user.mutex);

   int res = ESRCH;
   if (init) {
      *theUID = uid;
      *theGID = gid;
      res = 0;
   }

   DRETURN(res);
} /* get_admin_user() */

/****** uti/uidgid/get_admin_user_name() ***************************************
*  NAME
*     get_admin_user_name() -- Returns the admin user name
*
*  SYNOPSIS
*     const char* get_admin_user_name() 
*
*  FUNCTION
*     Returns the admin user name. 
*
*  INPUTS
*     void - None 
*
*  RESULT
*     const char* - Admin user name
*
*  NOTES
*     MT-NOTE: get_admin_user_name() is MT safe 
*******************************************************************************/
const char *
get_admin_user_name() {
   return admin_user.user_name;
}

/****** uti/uidgid/sge_has_admin_user() ****************************************
*  NAME
*     sge_has_admin_user() -- is there a admin user configured and set
*
*  SYNOPSIS
*     bool sge_has_admin_user() 
*
*  FUNCTION
*     Returns if there is a admin user setting configured and set. 
*
*  INPUTS
*     void - None 
*
*  RESULT
*     bool - result
*        true  - there is a setting
*
*  NOTES
*     MT-NOTE: sge_has_admin_user() is MT safe 
*******************************************************************************/
bool
sge_has_admin_user() {
   DENTER(TOP_LAYER);
   uid_t uid;
   gid_t gid;
   DRETURN(!(get_admin_user(&uid, &gid) == ESRCH));
}

/**
 * @brief Returns supplementary groups of the executing user.
 *
 * Calling function is responsible to free grp_array.
 *
 * Logs nothing (CS-3499): the component data reads the groups under the component mutex, and a log call there
 * deadlocks the thread, as sge_log() locks the same mutex for the host name. A group whose name cannot be looked up
 * gets its id as name, whether the group has no entry or the lookup failed.
 *
 * @param amount        of supplementary groups the user is part of
 * @param grp_array     containing elements with the grp id and name
 * @param err_str       variable where the function can store an error message
 * @param err_str_len   length of the error string buffer
 * @return              false in case on error or true in case of success
 *                      if true is returned the also amount and grp_array will be set.
 */
bool
ocs_get_groups(int *amount, ocs_grp_elem_t **grp_array, char *err_str, int err_str_len) {
   DENTER(TOP_LAYER);

   // check input parameter
   if (err_str == nullptr || err_str_len <= 0) {
      // nothing we can do here. caller should have specified the string.
      DRETURN(false);
   }
   if (amount == nullptr) {
      snprintf(err_str, err_str_len, "invalid input parameter (amount).");
      DRETURN(false);
   }
   if (grp_array == nullptr) {
      snprintf(err_str, err_str_len, "invalid input parameter (grp_array).");
      DRETURN(false);
   }

   // get maximum amount of supplementary group IDs
   int max_groups = static_cast<int>(sge_sysconf(SGE_SYSCONF_NGROUPS_MAX));
   if (max_groups == -1) {
      snprintf(err_str, err_str_len, "sge_sysconf(SGE_SYSCONF_NGROUPS_MAX) failed.");
      DRETURN(false);
   }

   // allocate buffer for group IDs
   auto *grp_id_list = reinterpret_cast<gid_t *>(sge_malloc(max_groups * sizeof(gid_t)));
   if (grp_id_list == nullptr) {
      snprintf(err_str, err_str_len, "Unable to allocate buffer that should hold group IDs");
      DRETURN(false);
   }

   // fetch group IDs
   int grp_ids = getgroups(max_groups, grp_id_list);
   if (grp_ids == -1) {
      snprintf(err_str, err_str_len, "getgroups() failed.");
      sge_free(&grp_id_list);
      DRETURN(false);
   }
   if (grp_ids == 0) {
      // success case: user has no supplementary groups
      *amount = 0;
      *grp_array = nullptr;
      sge_free(&grp_id_list);
      DRETURN(true);
   }

   // fetch group names and store them with corresponding IDs in the array to be returned
   auto array = reinterpret_cast<ocs_grp_elem_t *>(sge_malloc(grp_ids * sizeof(ocs_grp_elem_t)));
   if (array == nullptr) {
       snprintf(err_str, err_str_len, "Unable to allocate buffer that should hold group information");
       sge_free(&grp_id_list);
       DRETURN(false);
   }
   // reused by every lookup, ocs_getgrgid_r() allocates it on the first one
   char *buffer = nullptr;
   size_t buffer_size = 0;
   for (int i = 0; i < grp_ids; i++) {
      // try to get the name; ocs_getgrgid_r(), unlike sge_gid2group(), does not log a failed lookup (CS-3499)
      array[i].id = grp_id_list[i];
      struct group gr_entry{};
      const struct group *gr = ocs_getgrgid_r(grp_id_list[i], &gr_entry, &buffer, &buffer_size, 1, nullptr);

      // non-resolvable groups are no error. also OCS uses GIDs without name for job tracing
      if (gr != nullptr && gr->gr_name != nullptr && gr->gr_name[0] != '\0') {
         sge_strlcpy(array[i].name, gr->gr_name, MAX_STRING_SIZE);
      } else {
         snprintf(array[i].name, MAX_STRING_SIZE, gid_t_fmt, grp_id_list[i]);
      }
   }
   sge_free(&buffer);
   sge_free(&grp_id_list);
   *amount = grp_ids;
   *grp_array = array;
   DRETURN(true);
}

/**
 * @brief returns supplementary group ids for a specific user
 *
 * @param user user name
 * @param gid gid of the user
 * @param amount used to return the number of group ids
 * @param grp_array used to return the array of group ids
 * @param error_dstr dstring to return error messages
 * @return true if the supplementary group information could be retrieved, else false (and error_dstr contains the reason)
 */
bool
ocs_get_groups(const char *user, gid_t gid, int *amount, ocs_grp_elem_t **grp_array, dstring *error_dstr) {
   DENTER(TOP_LAYER);
   bool ret = true;

   if (amount == nullptr) {
      sge_dstring_sprintf(error_dstr, "invalid input parameter (amount).");
      DRETURN(false);
   }
   if (grp_array == nullptr) {
      sge_dstring_sprintf(error_dstr, "invalid input parameter (grp_array).");
      DRETURN(false);
   }

   // get maximum amount of supplementary group IDs
   int max_groups = static_cast<int>(sge_sysconf(SGE_SYSCONF_NGROUPS_MAX));
   if (max_groups == -1) {
      sge_dstring_sprintf(error_dstr, "sge_sysconf(SGE_SYSCONF_NGROUPS_MAX) failed.");
      DRETURN(false);
   }

   DPRINTF("max_groups=%d\n", max_groups);

   // allocate buffer for group IDs
   auto *grp_id_list = reinterpret_cast<gid_t *>(sge_malloc(max_groups * sizeof(gid_t)));
   if (grp_id_list == nullptr) {
      sge_dstring_sprintf(error_dstr, "Unable to allocate buffer that should hold group IDs");
      DRETURN(false);
   }

   // fetch group IDs
   // the number of groups is returned in the last argument: getgrouplist() returns it on Linux
   // only, on BSD and macOS it returns 0 on success
   int num_group_ids = max_groups;
#ifdef DARWIN
   static_assert(sizeof(gid_t) == sizeof(int), "Size of gid_t does not match that of type int!");
   int lret = getgrouplist(user, static_cast<int>(gid), reinterpret_cast<int *>(grp_id_list),
                           &num_group_ids);
#else
   int lret = getgrouplist(user, gid, grp_id_list, &num_group_ids);
#endif
   if (lret == -1) {
      sge_dstring_sprintf(error_dstr, "getgrouplist() failed.");
      sge_free(&grp_id_list);
      DRETURN(false);
   }

   DPRINTF("num_group_ids=%d\n", num_group_ids);

   if (num_group_ids == 0) {
      // success case: user has no supplementary groups (this case probably does not exist)
      *amount = 0;
      *grp_array = nullptr;
      sge_free(&grp_id_list);
      DRETURN(true);
   }

   // fetch group names and store them with corresponding IDs in the array to be returned
   auto array = reinterpret_cast<ocs_grp_elem_t *>(sge_malloc(num_group_ids * sizeof(ocs_grp_elem_t)));
   if (array == nullptr) {
       sge_dstring_sprintf(error_dstr, "Unable to allocate buffer that should hold group information");
       sge_free(&grp_id_list);
       DRETURN(false);
   }
   for (int i = 0; i < num_group_ids; i++) {
      // try to get the name
      array[i].id = grp_id_list[i];
      int lret = sge_gid2group(grp_id_list[i], array[i].name, MAX_STRING_SIZE, 1);

      // non-resolvable groups are no error. also OCS uses GIDs without name for job tracing
      if (lret != 0) {
          snprintf(array[i].name, MAX_STRING_SIZE, gid_t_fmt, grp_id_list[i]);
      }
   }
   sge_free(&grp_id_list);
   *amount = num_group_ids;
   *grp_array = array;
   DRETURN(ret);
}

/**
 * @brief Fills a dstring with the information about user, group, supplementary group's similar to the id-command.
 *
 * As sise effect the string will be printed to
 *
 * @param dstr       Dstring that will contain the information
 * @param uid        user ID
 * @param username   user name
 * @param gid        primary group ID
 * @param groupname  primary group name
 * @param amount     number of supplementary groups
 * @param grp_array  array with entries for each sup-grp (ID and name)
 */
void
ocs_id2dstring(dstring *dstr, uid_t uid, const char *username,
               gid_t gid, const char *groupname, int amount, ocs_grp_elem_t *grp_array) {
   DENTER(TOP_LAYER);
   sge_dstring_sprintf(dstr, "uid=" uid_t_fmt "(%s) gid=" gid_t_fmt "(%s) groups=", uid, username, gid, groupname);
   if (amount == 0) {
      sge_dstring_sprintf_append(dstr, "NONE\n");
   } else {
      bool is_first = true;
      for (int i = 0; i < amount; i++) {
         if (is_first) {
            is_first = false;
         } else {
            sge_dstring_append(dstr, ", ");
         }
         sge_dstring_sprintf_append(dstr, gid_t_fmt "(%s)", grp_array[i].id, grp_array[i].name);
      }
      sge_dstring_append_char(dstr, '\n');
   }
   DPRINTF("%s", sge_dstring_get_string(dstr));
   DRETURN_VOID;
}

/****** sge_urgency/sge_normalize_value() *******************************
*  NAME
*     sge_normalize_value() -- Returns normalized value with passed value range
*
*  SYNOPSIS
*     double sge_normalize_value(double value, double range_min, double
*     range_max)
*
*  FUNCTION
*     The value passed is normalized and resulting value (0.0-1.0) is returned
*     The value range passed is assumed. In case there is no range because
*     min/max are (nearly) equal 0.5 is returned.
*
*  INPUTS
*     double value     - Value to be normalized.
*     double range_min - Range minimum value.
*     double range_max - Range maximum value.
*
*  RESULT
*     double - Normalized value (0.0-1.0)
*
*  NOTES
*     MT-NOTE: sge_normalize_value() is MT safe
*******************************************************************************/
double sge_normalize_value(double value, double range_min, double range_max)
{
   if (range_max - range_min < std::numeric_limits<double>::epsilon())
      return 0.5;
   return (value - range_min) / (range_max - range_min);
}
