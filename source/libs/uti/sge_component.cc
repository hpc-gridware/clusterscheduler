/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2026 HPC-Gridware GmbH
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

#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <pthread.h>
#include <unistd.h>

#if defined(LINUX)
#  include <sys/syscall.h>
#elif defined(FREEBSD)
#  include <pthread_np.h>
#elif defined(SOLARIS)
#  include <thread.h>
#endif

#include "ocs_Bootstrap.h"
#include "ocs_Munge.h"
#include "sge_hostname.h"
#include "ocs_TerminationManager.h"
#include "sge_log.h"
#include "sge_mtutil.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Tokenizer.h"
#include "sge_security.h"
#include "sge_string.h"
#include "sge_uidgid.h"
#include "sge_unistd.h"
#include "sge_rmon_macros.h"
#include "sge_stdlib.h"

/** @file
 * @brief Identity of the running component: its names, users and hosts
 *
 * Implements @ref sge_component.h. The data lives in two places: a
 * process-wide block guarded by a mutex (host names and the user identities,
 * which every thread shares) and a thread-local block (thread name and id, log
 * buffer, exit function).
 */

#include "msg_common.h"
#include "msg_utilib.h"

#include "sge_component.h"

#include "ocs_Encoder.h"

#define MAX_LOG_BUFFER (8*1024)  ///< size of each thread's log buffer
#define MAX_COMP_NAME 32         ///< buffer size for a component or thread name
#define MAX_USER_GROUP 512       ///< buffer size for a user or group name
#define MAX_HOSTNAME (2*1024)    ///< buffer size for a host name

/// One identity the component can act as, with its resolved names and groups
struct sge_component_user_t {
   bool user_initialized; ///< Flag indicating if the user structure has already been initialized.
   uid_t uid; ///< User ID.
   gid_t gid; ///< Primary group ID.
   char username[MAX_USER_GROUP]; ///< User name.
   char groupname[MAX_USER_GROUP]; ///< Primary group name.

   bool supplementary_grp_initialized; ///< Flag indicating if supplementary groups are initialized.
   int amount; ///< Number of supplementary groups.
   ocs_grp_elem_t *grp_array; ///< Array containing supplementary group IDs and names.

   // CS-2640: pointers, not std::string values, so that sge_component_user_t -
   // and with it component_ts0_data below - stays trivially destructible and no
   // module registers an exit-time destructor for it.
   //
   // libuti is linked statically into the executable AND into every dlopen'able
   // library (libspoolb/c/d.so, libdrmaa.so), so each of them carries its own
   // definition of component_ts0_data. Because the qmaster is linked -rdynamic,
   // the executable's copy interposes and every module's references resolve to
   // that one address -- but each module's static initialisation still registers
   // a __cxa_atexit destructor for it. With a non-trivial destructor the strings
   // were then destroyed once per loaded module, which is a double free at
   // shutdown (found by AddressSanitizer).
   //
   // Allocated lazily by auth_info_string(), released by
   // component_ts0_destroy_user(). Only ever touched under component_ts0_data.mutex.
   std::string *unencoded_auth_info;  ///< string for building and caching the auth_info string (not encoded)
   std::string *encoded_auth_info;   ///< cached auth_info (when not using Munge it does never change again - for Munge every request is uniquely encrypted)
};

#define COMPONENT_MUTEX_NAME "component_mutex" ///< name used when logging waits on the mutex

/// Thread shared (level 0) component data: the users and the host names
struct sge_component_ts0_t {
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER; ///< mutex protecting the thread shared data
   sge_component_user_t users[COMPONENT_NUM_USERS];   ///< user specific information
   component_user_type_t current_user = COMPONENT_START_USER;  ///< the current user, index into the users array
   bool hosts_initialized = false;                    ///< have the host names been resolved yet?
   char qualified_hostname[MAX_HOSTNAME]; ///< Qualified hostname.
   char unqualified_hostname[MAX_HOSTNAME]; ///< Unqualified hostname.
};

/// The one process-wide instance of the shared component data
sge_component_ts0_t component_ts0_data{};

/// Thread local (level 0) component data: names, ids and the log buffer
struct sge_component_tl0_t {
   char log_buffer[MAX_LOG_BUFFER]; ///< Log buffer for storing log messages.
   int thread_id; ///< Thread ID.
   char thread_name[MAX_COMP_NAME]; ///< Name of the thread.

   ProgName component_id; ///< Component ID.
   char component_name[MAX_COMP_NAME]; ///< Name of the component.

   bool qmaster_internal; ///< Flag indicating if the component is qmaster internal.
   bool daemonized; ///< Flag indicating if the component is daemonized.
   sge_exit_func_t exit_func; ///< Exit function.
};

static pthread_once_t component_once = PTHREAD_ONCE_INIT;


namespace {
   /**
    * @brief What a function running under the component mutex has to log, logged once the mutex is released
    *
    * sge_log() asks component_get_unqualified_hostname() for the host name, which locks the component mutex. The
    * mutex is not recursive, so a log call while holding it deadlocks the thread (CS-3498, CS-3499). The functions
    * that run under the mutex collect their messages here, and their caller calls flush() after unlocking.
    */
   class DeferredLog {
      /// one message and the place that raised it
      struct Entry {
         int level;                  ///< the sge_log() level, e.g. LOG_ERR
         std::string message;        ///< the text
         std::source_location where; ///< the place that raised it
      };

      std::vector<Entry> entries_; ///< the messages, in the order they were raised
      bool fatal_{false};          ///< whether flush() terminates the process after logging

   public:
      /**
       * @brief Keep a message for flush()
       *
       * @param level the sge_log() level, e.g. LOG_ERR
       * @param message the text
       * @param where the place that raised it, filled in by the compiler
       * @return nothing
       */
      void add(const int level, std::string message,
               const std::source_location &where = std::source_location::current()) {
         entries_.push_back({level, std::move(message), where});
      }

      /**
       * @brief Keep the message of a failed assertion, flush() then aborts the process after logging
       *
       * Replaces an SGE_ASSERT under the component mutex: its log call deadlocked the thread, so the message is
       * logged and the process aborted once the mutex is released (CS-3499).
       *
       * @param where the place of the assertion, filled in by the compiler
       * @return nothing
       */
      void add_fatal(const std::source_location &where = std::source_location::current()) {
         add(LOG_CRIT, MSG_UNREC_ERROR, where);
         fatal_ = true;
      }

      /**
       * @brief Log the kept messages and abort the process if one of them was fatal
       *
       * The caller must not hold the component mutex.
       *
       * @return nothing; does not return after a fatal message
       */
      void flush() {
         for (const auto &[level, message, where] : entries_) {
            sge_log(level, message.c_str(), where.file_name(), static_cast<int>(where.line()));
         }
         entries_.clear();
         if (fatal_) {
            ocs::TerminationManager::trigger_abort();
         }
      }
   };
}

static pthread_key_t sge_component_tl0_key;

/**
 * @brief Set the component ID.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] component_id Component ID to set.
 */
static void set_component_id(sge_component_tl0_t *tl, ProgName component_id) {
   tl->component_id = component_id;
}

/**
 * @brief Set the component name.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] component_name Component name to set.
 */
static void set_component_name(sge_component_tl0_t *tl, const char *component_name) {
   if (component_name != nullptr) {
      strncpy(tl->component_name, component_name, sizeof(tl->component_name)-1);
   }
}

/**
 * @brief Set the daemonized flag.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] daemonized Daemonized flag to set.
 */
static void set_daemonized(sge_component_tl0_t *tl, bool daemonized) {
   tl->daemonized = daemonized;
}

/**
 * @brief Set the exit function.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] exit_func Exit function to set.
 */
static void set_exit_func(sge_component_tl0_t *tl, sge_exit_func_t exit_func) {
   tl->exit_func = exit_func;
}

/**
 * @brief Set the group ID.
 *
 * @param[in] user Pointer to the currently active user structure.
 * @param[in] gid Group ID to set.
 */
static void set_gid(sge_component_user_t *user, gid_t gid) {
   user->gid = gid;
}

/**
 * @brief Set the group name.
 *
 * @param[in] user Pointer to the currently active user structure.
 * @param[in] group_name Group name to set.
 */
static void set_group_name(sge_component_user_t *user, const char *group_name) {
   strncpy(user->groupname, group_name, sizeof(user->groupname) - 1);
}

/**
 * @brief Set the qualified hostname.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] qualified_hostname Qualified hostname to set.
 * @note expects the component_ts0_data mutex to be locked
 */
static void set_qualified_hostname(const char *qualified_hostname) {
   if (qualified_hostname != nullptr) {
      sge_strlcpy(component_ts0_data.qualified_hostname, qualified_hostname, sizeof(component_ts0_data.qualified_hostname));
   }
}

/**
 * @brief Set the qmaster internal flag.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] qmaster_internal Qmaster internal flag to set.
 */
static void set_qmaster_internal(sge_component_tl0_t *tl, bool qmaster_internal) {
   tl->qmaster_internal = qmaster_internal;
}

/**
 * @brief Set the supplementary groups.
 *
 * @param[in] user Pointer to the currently active user structure.
 * @param[in] amount Number of supplementary groups.
 * @param[in] grp_array Array of supplementary group elements.
 */
static void set_supplementray_groups(sge_component_user_t *user, int amount, ocs_grp_elem_t *grp_array) {
   user->amount = amount;
   user->grp_array = grp_array;
}

/**
 * @brief Set the thread name.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] thread_name Thread name to set.
 */
static void set_thread_name(sge_component_tl0_t *tl, const char *thread_name) {
   if (thread_name != nullptr) {
      strncpy(tl->thread_name, thread_name, sizeof(tl->thread_name)-1);
   }
}

/**
 * @brief Tell whether the calling thread is the main thread of the process
 *
 * @return true for the thread that started the process, false for every
 *         thread created later, and false where the platform cannot tell
 */
static bool is_main_thread() {
#if defined(LINUX)
   return syscall(SYS_gettid) == getpid();
#elif defined(DARWIN) || defined(FREEBSD)
   return pthread_main_np() == 1;
#elif defined(SOLARIS)
   return thr_main() == 1;
#else
   return false;
#endif
}

/**
 * @brief Make the logical thread name visible to the operating system
 *
 * perf, top -H and debuggers then show "worker", "scheduler", ... instead of
 * the process name for every thread. The name is cut to the 15 characters the
 * kernels allow. The main thread is left alone: on Linux its name is the
 * process name in /proc/<pid>/comm, which ps, pgrep, killall and the test
 * suite use to find a daemon. Failures are ignored, the name is diagnostic.
 *
 * Used for the threads that register a component name and for the threads of
 * the communication library (CS-3012).
 *
 * @param[in] thread_name logical name of the calling thread, may be nullptr
 */
void ocs_set_os_thread_name(const char *thread_name) {
   if (thread_name == nullptr || *thread_name == '\0' || is_main_thread()) {
      return;
   }
   char name[16];
   strncpy(name, thread_name, sizeof(name) - 1);
   name[sizeof(name) - 1] = '\0';
#if defined(LINUX) || defined(SOLARIS)
   pthread_setname_np(pthread_self(), name);
#elif defined(DARWIN)
   pthread_setname_np(name);
#elif defined(FREEBSD)
   pthread_set_name_np(pthread_self(), name);
#endif
}

/**
 * @brief Set the user ID.
 *
 * @param[in] user Pointer to the currently active user structure.
 * @param[in] uid User ID to set.
 */
static void set_uid(sge_component_user_t *user, uid_t uid) {
   user->uid = uid;
}

/**
 * @brief Set the unqualified hostname.
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @param[in] unqualified_hostname Unqualified hostname to set.
 * @note expects the component_ts0_data mutex to be locked
 */
static void set_unqualified_hostname(const char *unqualified_hostname) {
   if (unqualified_hostname != nullptr) {
      sge_strlcpy(component_ts0_data.unqualified_hostname, unqualified_hostname, sizeof(component_ts0_data.unqualified_hostname));
   }
}

/**
 * @brief Set the username.
 *
 * @param[in] user Pointer to the currently active user structure.
 * @param[in] username Username to set.
 */
static void set_username(sge_component_user_t *user, const char *username) {
   strncpy(user->username, username, sizeof(user->username)-1);
}

/**
 * @brief The auth_info string of a user slot, created on first use.
 *
 * See sge_component_user_t: these are pointers so that the enclosing global
 * has no destructor to be registered - and run - once per loaded module.
 *
 * @param[in,out] s the member to return, allocated when still nullptr
 * @return reference to the string
 *
 * @note the caller needs to hold the component mutex
 */
static std::string &
auth_info_string(std::string *&s) {
   if (s == nullptr) {
      s = new std::string();
   }
   return *s;
}

/// The function that looks up the passwd entry of the user; tests replace it to make the lookup fail (CS-3499)
static ocs_component_getpwuid_func_t component_getpwuid_func = ocs_getpwuid_r;

/// The function that looks up the group entry of the primary group; tests replace it (CS-3499)
static ocs_component_getgrgid_func_t component_getgrgid_func = ocs_getgrgid_r;

/**
 * @brief Replace the functions that look up the user and the group name, for tests
 *
 * For module tests only, before any other thread runs. The current user counts as not initialized afterwards, and its
 * cached auth info is dropped, so the next access looks the names up through the replacements.
 *
 * @param getpwuid_func the replacement of ocs_getpwuid_r(), nullptr restores it
 * @param getgrgid_func the replacement of ocs_getgrgid_r(), nullptr restores it
 *
 * @return nothing
 */
void
ocs_component_set_user_lookup_funcs(const ocs_component_getpwuid_func_t getpwuid_func,
                                    const ocs_component_getgrgid_func_t getgrgid_func) {
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   component_getpwuid_func = getpwuid_func != nullptr ? getpwuid_func : ocs_getpwuid_r;
   component_getgrgid_func = getgrgid_func != nullptr ? getgrgid_func : ocs_getgrgid_r;
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   user->user_initialized = false;
   // component_get_auth_info() looks the user up only while its cached string is empty
   if (user->unencoded_auth_info != nullptr) {
      user->unencoded_auth_info->clear();
   }
   if (user->encoded_auth_info != nullptr) {
      user->encoded_auth_info->clear();
   }
   guard.unlock();
}

/**
 * @brief Initialize the thread shared user data.
 *
 * Fills in user specific data for the current user.
 * We do lazy initialization of the supplementary groups, they are only initialized when first needed.
 * The caller needs to hold the component mutex.
 *
 * CS-3499: the names are looked up with functions that log nothing, the errors go to @p log, which the caller flushes
 * after unlocking. sge_uid2user() and sge_gid2group() logged, and so did the SGE_ASSERT around them, while the mutex
 * was held, and sge_log() locks it again for the host name: the thread deadlocked. A user or a primary group without
 * a name is still fatal, flush() aborts the process; until then the name is empty.
 *
 * @param[in,out] log receives the errors of the lookups
 *
 * @return nothing
 */
static void component_ts0_init_user(DeferredLog &log) {
   // assuming that we hold the component mutex
   // setup uid/gid and corresponding names
   const uid_t uid = geteuid();
   const gid_t gid = getegid();
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   set_uid(user, uid);
   set_gid(user, gid);

   std::vector<char> buffer;
   struct passwd pw_entry{};
   int lookup_error = 0;
   const struct passwd *pw = component_getpwuid_func(uid, &pw_entry, buffer, MAX_NIS_RETRIES, &lookup_error);
   if (pw != nullptr && pw->pw_name != nullptr) {
      set_username(user, pw->pw_name);
   } else {
      std::string message;
      if (lookup_error != 0) {
         ocs::uti::sprintf_assign(message, MSG_UIDGID_GETPWUIDFAILED_uS, uid, ocs_strerror(lookup_error));
      } else {
         ocs::uti::sprintf_assign(message, MSG_UIDGID_UIDUNKNOWN_u, uid);
      }
      log.add(LOG_ERR, std::move(message));
      log.add_fatal();
      set_username(user, "");
   }

   // a group with an empty name counts as unknown, as in sge_getgrgid_r()
   buffer.clear();
   struct group gr_entry{};
   lookup_error = 0;
   const struct group *gr = component_getgrgid_func(gid, &gr_entry, buffer, MAX_NIS_RETRIES, &lookup_error);
   if (gr != nullptr && gr->gr_name != nullptr && gr->gr_name[0] != '\0') {
      set_group_name(user, gr->gr_name);
   } else {
      std::string message;
      ocs::uti::sprintf_assign(message, MSG_UIDGID_GETGRGIDFAILED_gS, gid,
                               lookup_error != 0 ? ocs_strerror(lookup_error) : "no such group");
      log.add(LOG_ERR, std::move(message));
      log.add_fatal();
      set_group_name(user, "");
   }
   user->user_initialized = true;

   // supplementary groups are lazy initialized in component_get
   user->supplementary_grp_initialized = false;
   set_supplementray_groups(user, 0, nullptr);

   // initialize auth info strings
   if (user->unencoded_auth_info != nullptr) {
      user->unencoded_auth_info->clear();
   }
   if (user->encoded_auth_info != nullptr) {
      user->encoded_auth_info->clear();
   }
}

/// ocs_get_groups() of the executing user, one of its two overloads
static constexpr ocs_component_get_groups_func_t component_default_get_groups = ocs_get_groups;

/// The function that reads the supplementary groups; tests replace it to make the read fail (CS-3498)
static ocs_component_get_groups_func_t component_get_groups_func = component_default_get_groups;

/**
 * @brief Replace the function that reads the supplementary groups of the executing user, for tests
 *
 * For module tests only. The pointer is read under the component mutex but written without it, so it must be set
 * before any other thread runs and before the groups are read the first time.
 *
 * @param func the replacement, nullptr restores ocs_get_groups()
 */
void
ocs_component_set_get_groups_func(const ocs_component_get_groups_func_t func) {
   component_get_groups_func = func != nullptr ? func : component_default_get_groups;
}

/**
 * @brief Initialize the thread shared data for supplemantary groups.
 *
 * The function is called on demand, when the data is first needed.
 * The caller needs to hold the component mutex. The error of ocs_get_groups() is a std::string since CS-3424.
 *
 * CS-3498: the error is returned instead of logged. sge_log() takes the component mutex for the host name, and the
 * mutex is not recursive, so logging here deadlocked the thread; the caller logs the error after unlocking.
 *
 * @param[out] err_str receives the reason when the groups cannot be read, is left alone otherwise
 * @return true if the groups were read, false otherwise; the data counts as initialized in both cases
 */
static bool component_ts0_init_supplementary_groups(std::string &err_str) {
   // assuming that we hold the component mutex
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   int amount_l = 0;
   ocs_grp_elem_t *grp_array_l = nullptr;
   const bool lret = component_get_groups_func(&amount_l, &grp_array_l, err_str);
   set_supplementray_groups(user, amount_l, grp_array_l);
   user->supplementary_grp_initialized = true;
   return lret;
}

/**
 * @brief Destroy the thread shared user specific data.
 *
 * The function is called from component_ts0_destroy().
 */
static void component_ts0_destroy_user(component_user_type_t user_type) {
   // the one place the strings are released, and it nulls the pointers, so a
   // second call is harmless - unlike the compiler generated destructor this
   // replaces
   delete component_ts0_data.users[user_type].unencoded_auth_info;
   component_ts0_data.users[user_type].unencoded_auth_info = nullptr;
   delete component_ts0_data.users[user_type].encoded_auth_info;
   component_ts0_data.users[user_type].encoded_auth_info = nullptr;
   if (component_ts0_data.users[user_type].supplementary_grp_initialized) {
      ocs::uti::c_free(component_ts0_data.users[user_type].grp_array);
   }
}

/// The function that resolves the name of the own host; tests replace it (CS-3499)
static ocs_component_gethostbyname_func_t component_gethostbyname_func = sge_gethostbyname;

/**
 * @brief Replace the function that resolves the name of the own host, for tests
 *
 * For module tests only, before any other thread runs. The host names count as not resolved afterwards, so the next
 * access resolves them through the replacement.
 *
 * @param func the replacement of sge_gethostbyname(), nullptr restores it
 *
 * @return nothing
 */
void
ocs_component_set_gethostbyname_func(const ocs_component_gethostbyname_func_t func) {
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   component_gethostbyname_func = func != nullptr ? func : sge_gethostbyname;
   component_ts0_data.hosts_initialized = false;
   guard.unlock();
}

/**
 * @brief Abort the process because the own host cannot be resolved, as the SGE_ASSERT did that this replaces
 *
 * Called without the component mutex (CS-3499), so the critical message can be logged.
 *
 * @param where the place of the failed check, filled in by the compiler
 * @return does not return
 */
[[noreturn]] static void
component_hosts_fatal(const std::source_location &where = std::source_location::current()) {
   sge_log(LOG_CRIT, MSG_UNREC_ERROR, where.file_name(), static_cast<int>(where.line()));
   ocs::TerminationManager::trigger_abort();
   std::abort();
}

/**
 * @brief Resolve the name of the host where the component is running into the qualified and the unqualified name
 *
 * Runs without the component mutex (CS-3499): sge_gethostbyname() and sge_gethostbyaddr() log a slow lookup, and
 * the SGE_ASSERTs this replaces logged a failed one, while the mutex was held; sge_log() locks it again for the host
 * name and the thread deadlocked. A host that cannot be resolved is still fatal, the process is aborted.
 *
 * A resolver that gives a short name is asked again by address, which works for an IPv4 address only; for an IPv6
 * address the short name is taken as the qualified one, as aborting a host the resolver knows would be worse than a
 * name without domain (CS-3501).
 *
 * @param[out] qualified_hostname receives the qualified name
 * @param[out] unqualified_hostname receives the unqualified name; left alone when the qualified name has none (an
 *                                  empty name or one starting with '.')
 *
 * @return nothing
 */
static void
component_resolve_hosts(std::string &qualified_hostname, std::string &unqualified_hostname) {
   // setup short and long hostnames
   char tmp_str[CL_MAXHOSTNAMELEN + 1] {}; // gethostname() may leave a cut name unterminated
   /* Fetch hostnames */
   if (gethostname(tmp_str, CL_MAXHOSTNAMELEN) != 0) {
      component_hosts_fatal();
   }
   struct hostent *hent = component_gethostbyname_func(tmp_str, nullptr);
   if (hent == nullptr) {
      component_hosts_fatal();
   }
   qualified_hostname = hent->h_name;
   if (const auto s = sge_dirname(hent->h_name, '.')) {
      unqualified_hostname = *s;
   }
   /* Bad resolving in some networks leads to short qualified host names */
   // CS-3501: the address was copied with its own length into an 8-byte buffer, an IPv6 address (16 bytes)
   // overflowed it. sge_gethostbyaddr() takes an IPv4 address only, so only such an address is looked up; for any
   // other one the short name stays the qualified name, the name the resolver gave.
   if (qualified_hostname == unqualified_hostname && hent->h_addrtype == AF_INET &&
       hent->h_length == static_cast<int>(sizeof(struct in_addr)) && hent->h_addr_list != nullptr &&
       hent->h_addr_list[0] != nullptr) {
      struct in_addr addr{};
      memcpy(&addr, hent->h_addr_list[0], sizeof(addr));
      struct hostent *hent2 = sge_gethostbyaddr(&addr, nullptr);
      if (hent2 == nullptr) {
         sge_free_hostent(&hent);
         component_hosts_fatal();
      }
      qualified_hostname = hent2->h_name;
      if (const auto s = sge_dirname(hent2->h_name, '.')) {
         unqualified_hostname = *s;
      }
      sge_free_hostent(&hent2);
   }
   sge_free_hostent(&hent);
}

/**
 * @brief Resolve the host names on the first call, without holding the component mutex
 *
 * The resolution runs unlocked, see component_resolve_hosts(). A log line raised by it asks for the host name and
 * comes back here; the thread local flag makes that call return at once, so the line is logged with the name
 * resolved so far, at the start an empty one. Two threads that come here first both resolve, the first one to finish
 * stores its result.
 *
 * @note must be called without holding the component mutex
 *
 * @return nothing
 */
static void
component_ensure_hosts_initialized() {
   // true while the calling thread resolves the host names
   thread_local bool resolving = false;
   if (resolving) {
      return;
   }

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   if (component_ts0_data.hosts_initialized) {
      return;
   }
   guard.unlock();

   std::string qualified_hostname;
   std::string unqualified_hostname;
   {
      /// resets the flag also when the resolution throws, the thread would never resolve again otherwise
      struct ResolvingGuard {
         bool &flag; ///< the flag to reset
         /** @brief Reset the flag */
         ~ResolvingGuard() {
            flag = false;
         }
      } resolving_guard{resolving};
      resolving = true;
      component_resolve_hosts(qualified_hostname, unqualified_hostname);
   }

   guard.lock();
   if (!component_ts0_data.hosts_initialized) {
      set_qualified_hostname(qualified_hostname.c_str());
      if (!unqualified_hostname.empty()) {
         set_unqualified_hostname(unqualified_hostname.c_str());
      }
      component_ts0_data.hosts_initialized = true;
   }
   guard.unlock();
}

/**
 * @brief Initialize the thread shared data.
 *
 * The function can be called during a component's initialization.
 * Otherwise, data is initialized on demand.
 *
 * The host names are resolved before the mutex is taken, the errors of the user lookup are logged after it is
 * released (CS-3499).
 *
 * @return nothing
 */
void component_ts0_init() {
   component_ensure_hosts_initialized();

   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   component_ts0_init_user(log);
   guard.unlock();
   log.flush();
}

/**
 * @brief Destroy the thread shared data.
 *
 * The function shall be called in the component's exit function.
 */
void component_ts0_destroy() {
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);

   for (int i = COMPONENT_FIRST_USER; i < COMPONENT_NUM_USERS; i++) {
      component_ts0_destroy_user(component_user_type_t(i));
   }

   guard.unlock();
}

/**
 * @brief Destroy the thread-local component structure.
 *
 * Registered with `pthread_key_create()`, runs when a thread with data exits.
 *
 * @param[in] tl Pointer to the thread-local component structure, made with ocs::uti::create() by GET_SPECIFIC.
 */
static void component_tl0_destroy(void *tl) {
   auto *_tl = static_cast<sge_component_tl0_t *>(tl);

   // wrapping structure
   ocs::uti::destroy(_tl);
}

/**
 * @brief Initialize the thread-local component structure.
 *
 * The structure comes zeroed from ocs::uti::create() in GET_SPECIFIC, this sets the defaults. Nothing here may
 * trace: a trace message asks for the thread name, which would come back here before the structure is stored.
 * The setters only assign, so monitoring stays as it is - switching it off here switched it off for every
 * other thread of the process as well (CS-3807).
 *
 * @param[in] tl Pointer to the thread-local component structure.
 * @return nothing
 */
static void component_tl0_init(sge_component_tl0_t *tl) {
   set_component_id(tl, UNKNOWN_APP);
   set_component_name(tl, "unknown");
   set_thread_name(tl, "unknown");
   set_daemonized(tl, false);
   set_qmaster_internal(tl, false);
}

/**
 * @brief Initialize the thread-local key for the component structure.
 */
static void component_thread_local_once_init() {
   pthread_key_create(&sge_component_tl0_key, component_tl0_destroy);
}

/**
 * @brief Initialize the component for multi-threading.
 */
static void component_mt_init() {
   pthread_once(&component_once, component_thread_local_once_init);
}

/**
 * @brief Class to initialize the component for multi-threading.
 */
class ComponentThreadInit {
public:
   /**
    * @brief Constructor that initializes the component for multi-threading.
    */
   ComponentThreadInit() {
      component_mt_init();
   }
};

/**
 * @brief Static instance to ensure the constructor is called, initializing the pthread key.
 * @note Although not used, the constructor call has the side effect to initialize the pthread key, so do not delete.
 */
static ComponentThreadInit component_component_obj{};

/**
 * @brief Check if the component is daemonized.
 *
 * @return True if the component is daemonized, false otherwise.
 */
bool component_is_daemonized() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->daemonized;
}

/**
 * @brief Get the component ID.
 *
 * @return The component ID.
 */
ProgName component_get_component_id() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->component_id;
}

/**
 * @brief Get the component name.
 *
 * @return The component name.
 */
const char *component_get_component_name() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->component_name;
}

/**
 * @brief Get the exit function.
 *
 * @return The exit function.
 */
sge_exit_func_t component_get_exit_func() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->exit_func;
}

/**
 * @brief Get the group ID.
 *
 * @return The group ID.
 */
gid_t component_get_gid() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const gid_t ret = user->gid;
   guard.unlock();
   log.flush();

   return ret;
}

/**
 * @brief Get the group name.
 *
 * @return The group name.
 */
const char *component_get_groupname() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const char *ret = user->groupname;
   guard.unlock();
   log.flush();

   return ret;
}

/**
 * @brief Get the thread local log buffer.
 *
 * The buffer of the log macros of uti/sge_log.h and the paired log and answer macros of sgeobj/sge_answer.h. Other
 * code does not read it (CS-609, code check check_log_buffer): what it holds depends on the log macros run before
 * on this thread.
 *
 * @return Pointer to the log buffer.
 */
char *component_get_log_buffer() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->log_buffer;
}

/**
 * @brief Get the size of the log buffer.
 *
 * @return The size of the log buffer.
 */
size_t component_get_log_buffer_size() {
   return MAX_LOG_BUFFER;
}

/**
 * @brief Get the qualified hostname.
 *
 * @return The qualified hostname.
 */
const char *component_get_qualified_hostname() {
   // CS-3499: resolved without holding the mutex, the resolver logs
   component_ensure_hosts_initialized();

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   const char *qualified_hostname = component_ts0_data.qualified_hostname;
   guard.unlock();

   return qualified_hostname;
}

/**
 * @brief Get the supplementary groups.
 *
 * They are read on the first call; an error of that read is logged once the component mutex is released (CS-3498).
 *
 * @param[out] amount Number of supplementary groups.
 * @param[out] grp_array Array of supplementary group elements.
 */
void component_get_supplementray_groups(int *amount, ocs_grp_elem_t **grp_array) {
   // CS-3498: an error is logged only after the mutex is released, sge_log() locks it again
   std::string err_str;
   bool groups_read = true;

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   // Lazy initialize of supplementary groups.
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->supplementary_grp_initialized) {
      groups_read = component_ts0_init_supplementary_groups(err_str);
   }

   // Pass values to caller
   *amount = user->amount;
   *grp_array = user->grp_array;
   guard.unlock();

   if (!groups_read) {
      ERROR(SFNMAX, err_str.c_str());
   }
}

/**
 * @brief Get the thread ID.
 *
 * @return The thread ID.
 */
int component_get_thread_id() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->thread_id;
}

/**
 * @brief Get the thread name.
 *
 * @return The thread name.
 */
const char *component_get_thread_name() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->thread_name;
}

/**
 * @brief Get the user ID.
 *
 * @return The user ID.
 */
uid_t component_get_uid() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const uid_t ret = user->uid;
   guard.unlock();
   log.flush();

   return ret;
}

/**
 * @brief Get the unqualified hostname.
 *
 * @return The unqualified hostname.
 */
const char *component_get_unqualified_hostname() {
   // CS-3499: resolved without holding the mutex, the resolver logs; sge_log() itself comes here
   component_ensure_hosts_initialized();

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   const char *unqualified_hostname = component_ts0_data.unqualified_hostname;
   guard.unlock();

   return unqualified_hostname;
}

/**
 * @brief Get the username.
 *
 * @return The username.
 */
const char *component_get_username() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const char *ret = user->username;
   guard.unlock();
   log.flush();

   return ret;
}

/**
 * @brief Check if the component is qmaster internal.
 *
 * @return True if the component is qmaster internal, false otherwise.
 */
bool component_is_qmaster_internal() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->qmaster_internal;
}

/**
 * @brief Set the component ID and name.
 *
 * @param[in] component_id Component ID to set.
 */
void component_set_component_id(ProgName component_id) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_component_id(tl, component_id);
   set_component_name(tl, to_cstr(component_id));
}

/**
 * @brief Override the component name independently of the component id.
 *
 * component_set_component_id() forces the name to the ProgName's string. A
 * client (e.g. the Python bridge) can use a generic ProgName for the protocol
 * while presenting a custom commlib / qping identity by calling this afterwards,
 * before enrolling.
 *
 * @param[in] component_name Component name to set.
 */
void component_set_component_name(const char *component_name) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_component_name(tl, component_name);
}

/**
 * @brief Set the daemonized flag.
 *
 * @param[in] daemonized Daemonized flag to set.
 */
void component_set_daemonized(bool daemonized) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_daemonized(tl, daemonized);
}

/**
 * @brief Set the exit function.
 *
 * @param[in] exit_func Exit function to set.
 */
void component_set_exit_func(sge_exit_func_t exit_func) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_exit_func(tl, exit_func);
}

/**
 * @brief Set the qmaster internal flag.
 *
 * @param[in] qmaster_internal Qmaster internal flag to set.
 */
void component_set_qmaster_internal(bool qmaster_internal) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_qmaster_internal(tl, qmaster_internal);
}

/**
 * @brief Set the qualified hostname.
 *
 * @param[in] qualified_hostname Qualified hostname to set.
 *
 * @return nothing
 */
void component_set_qualified_hostname(const char *qualified_hostname) {
   // CS-3499: resolved without holding the mutex, the resolver logs
   component_ensure_hosts_initialized();

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   set_qualified_hostname(qualified_hostname);
   guard.unlock();
}

/**
 * @brief Set the thread ID.
 *
 * @param[in] thread_id Thread ID to set.
 */
void component_set_thread_id(int thread_id) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   tl->thread_id = thread_id;
}

/**
 * @brief Set the thread name, also at OS level for every thread but the main thread
 *
 * @param[in] thread_name Thread name to set.
 */
void component_set_thread_name(const char *thread_name) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_thread_name(tl, thread_name);
   ocs_set_os_thread_name(thread_name);
}

/**
 * @brief Log the component details as debug output
 *
 * @return nothing
 */
void component_do_log() {
   DENTER(TOP_LAYER);

   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);

   DPRINTF("THREAD ===\n");
   DPRINTF("   thread_name                      >%s<\n", tl->thread_name);
   DPRINTF("   thread_id                        >%d<\n", tl->thread_id);
   DPRINTF("   qmaster_internal                 >%s<\n", tl->qmaster_internal ? "true" : "false");
   DPRINTF("COMPONENT ===\n");
   DPRINTF("   component_id                     >%d<\n", tl->component_id);
   DPRINTF("   component_name                   >%s<\n", tl->component_name);
   DPRINTF("   daemonized                       >%s<\n", tl->daemonized ? "true" : "false");
   DPRINTF("   exit_func                        >%p<\n", reinterpret_cast<void *>(tl->exit_func));

   // thread shared info
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   DPRINTF("HOST ===\n");
   DPRINTF("   qualified_hostname               >%s<\n", component_ts0_data.qualified_hostname);
   DPRINTF("   unqualified_hostname             >%s<\n", component_ts0_data.unqualified_hostname);

   DPRINTF("USER ===\n");
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   DPRINTF("   uid                              >%d<\n", user->uid);
   DPRINTF("   gid                              >%d<\n", user->gid);
   DPRINTF("   username                         >%s<\n", user->username);
   DPRINTF("   groupname                        >%s<\n", user->groupname);
   DPRINTF("   supplementary_grp_initialized    >%s<\n", user->supplementary_grp_initialized ? "true" : "false");
   if (user->supplementary_grp_initialized) {
      for (int i = 0; i < user->amount; i++) {
         DPRINTF("      grp_array               >%s< >%d<\n", user->grp_array[i].name, user->grp_array[i].id);
      }
   }
   guard.unlock();

   DRETURN_VOID;
}

/**
 * @brief Set the current user type.
 *
 * Sets the current user type. This can be the start user or the admin user.
 * The function is currently only called in sge_execd which does a user switch
 * between the start user (root) and the admin user.
 *
 * @param[in] type The user Type to set (COMPONENT_START_USER or COMPONENT_ADMIN_USER).
 *
 * @return nothing
 */
void
component_set_current_user_type(component_user_type_t type) {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   if (type >= COMPONENT_FIRST_USER && type < COMPONENT_NUM_USERS) {
      component_ts0_data.current_user = type;
      if (!component_ts0_data.users[type].user_initialized) {
         component_ts0_init_user(log);
      }
   }
   guard.unlock();
   log.flush();
}

/**
 * @brief Get an authentification information string for the current user.
 *
 * Returns a string containing the user ID, group ID, username, groupname and supplementary groups.
 * It is encrypted, either by a simple custom encryption or by Munge.
 * The custom encryption is generated once and is cached, as it will never change.
 * For Munge authentication a new certificate is generated for every call.
 *
 * @return the encoded authentication information, or nullptr if it could not
 *         be produced. The caller owns the string and must free it.
 *
 * Aborts the process after logging when the user or the primary group cannot be looked up (CS-3499),
 * as the SGE_ASSERT did that this replaces.
 */
char *
component_get_auth_info() {
   DENTER(TOP_LAYER);
   char *ret = nullptr;
   // Errors are collected here and logged only after the mutex is released:
   // sge_log() calls component_get_unqualified_hostname(), which locks the same
   // non-recursive mutex, so logging while holding it deadlocks the thread.
   std::string error;
   // the errors of the user lookup and of reading the supplementary groups (CS-3498, CS-3499)
   DeferredLog log;

   // CS-3499: asked before the mutex is taken, the first call reads the bootstrap file, which logs its errors
   const bool use_munge = ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE);

   // CS-3710: in Munge mode the payload is bound to its sender (program name + host) so a receiver
   // can reject a credential replayed in the wrong direction. Both values are read before the
   // mutex is taken: component_get_qualified_hostname() locks the same non-recursive mutex and
   // would otherwise deadlock. They are constant for the life of the process.
   const char *sender_prog = nullptr;
   const char *sender_host = nullptr;
   if (use_munge) {
      sender_prog = component_get_component_name();
      sender_host = component_get_qualified_hostname();
      if (sender_prog == nullptr) {
         sender_prog = "";
      }
      if (sender_host == nullptr) {
         sender_host = "";
      }
   }

   ocs::uti::ScopedMutex guard(COMPONENT_MUTEX_NAME, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];

   // initialize the unencrypted auth info if not already done
   if (auth_info_string(user->unencoded_auth_info).empty()) {
      if (!user->user_initialized) {
         component_ts0_init_user(log);
      }
      if (!user->supplementary_grp_initialized) {
         // CS-3498: the error is logged after the mutex is released, as the others
         if (std::string groups_err_str; !component_ts0_init_supplementary_groups(groups_err_str)) {
            log.add(LOG_ERR, std::move(groups_err_str));
         }
      }

      // create one compact string containing primary user and group information as
      // well as supplementary groups (id and names)
      uid_t uid = user->uid;
      gid_t gid = user->gid;
      const char *username = user->username;
      const char *groupname = user->groupname;
#if defined (ENABLE_DEBUG_CHECKS)
      // for testing purposes we want to be able to fake the user information
      const char *fake_uid = sge_getenv("SGE_DEBUG_FAKE_UID");
      // strict (CS-3438): a value that is no number is ignored; signed, so that -1 fakes the largest id as before
      if (long fake = 0; fake_uid != nullptr && ocs::uti::parse_number(fake_uid, fake)) {
         uid = static_cast<uid_t>(fake);
      }
      const char *fake_gid = sge_getenv("SGE_DEBUG_FAKE_GID");
      if (long fake = 0; fake_gid != nullptr && ocs::uti::parse_number(fake_gid, fake)) {
         gid = static_cast<gid_t>(fake);
      }
      const char *fake_username = sge_getenv("SGE_DEBUG_FAKE_USERNAME");
      if (fake_username != nullptr) {
         printf("===> faking user name %s\n", fake_username);
         username = fake_username;
      }
      const char *fake_groupname = sge_getenv("SGE_DEBUG_FAKE_GROUPNAME");
      if (fake_groupname != nullptr) {
         groupname = fake_groupname;
      }
#endif

      // write user/group info into a string
      constexpr char sep = static_cast<char>(0xff);
      std::ostringstream user_group_stream;
      user_group_stream << uid << sep << gid << sep << username << sep << groupname << sep << user->amount;
      for (int i = 0; i < user->amount; i++) {
         user_group_stream << sep << user->grp_array[i].id << sep << user->grp_array[i].name;
      }
      *user->unencoded_auth_info = user_group_stream.str();
   }

   if (use_munge) {
#if defined(OCS_WITH_MUNGE)
      // The function pointers are filled by Munge::initialize(), which dlopen's
      // libmunge. Without it they are null and calling through them is a crash,
      // not an error -- the configuration alone does not guarantee the library
      // was loaded in this process.
      if (!ocs::uti::Munge::is_initialized()) {
         ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_MUNGE_NOT_INITIALIZED);
      } else {
         // we need to encode the auth info in every call to this function
         // even if the user information and the payload will never change
         // munge certificates are valid for a limited time only and for a single use
         //
         // CS-3710: bind the credential to its sender by appending the program name and host to the
         // payload that is signed by Munge. This is done here (not in the cached base payload) so the
         // sender identity always reflects the current security mode and the non-Munge format stays
         // unchanged. The receiver finds the two values as the last two tokens of the payload.
         constexpr char sep = static_cast<char>(0xff);
         std::string munge_payload = *user->unencoded_auth_info;
         munge_payload += sep;
         munge_payload += sender_prog;
         munge_payload += sep;
         munge_payload += sender_host;

         char *munge_auth_info = nullptr;
         const munge_err_t err = ocs::uti::Munge::munge_encode_func(&munge_auth_info, nullptr,
            munge_payload.c_str(), static_cast<int>(munge_payload.length() + 1));
         if (err != EMUNGE_SUCCESS) {
            ocs::uti::sprintf_assign(error, MSG_UTI_MUNGE_ENCODE_FAILED_S, ocs::uti::Munge::munge_strerror_func(err));
         } else {
            ret = munge_auth_info;
         }
      }
#else
      ocs::uti::sprintf_assign(error, SFNMAX, MSG_GDI_BUILT_WITHOUT_MUNGE);
#endif
   } else {
      // encrypt and store the information once - it will never change
      std::string &encoded = auth_info_string(user->encoded_auth_info);
      if (encoded.empty()) {
         ocs::Encoder::encode(*user->unencoded_auth_info, encoded);
      }

      // if available we return the cached auth info
      if (!encoded.empty()) {
         ret = strdup(encoded.c_str());
      }
   }

   guard.unlock();

   if (!error.empty()) {
      log.add(LOG_ERR, std::move(error));
   }
   // aborts the process when the user could not be looked up, ret is not returned then
   log.flush();

   DRETURN(ret);
}

/**
 * @brief Parse the authentication information string.
 *
 * Parses a given authentication information string and extracts the user ID, group ID, username, groupname and supplementary groups.
 * It can either be encrypted by a simple custom encryption or by Munge.
 *
 * The numbers in it are parsed strictly with ocs::uti::parse_number(): text after a number or a number out of range
 * is an error (CS-3423). The client writes them with printf formats, so a valid request never has either.
 *
 * @param[out] error receives the error message, its content is replaced; untouched on success
 * @param[in] auth_info Authentication information string to parse.
 * @param[out] uid Pointer to the user ID.
 * @param[out] user Pointer to the username.
 * @param[in] user_len Length of the username buffer.
 * @param[out] gid Pointer to the group ID.
 * @param[out] group Pointer to the groupname.
 * @param[in] group_len Length of the groupname buffer.
 * @param[out] amount Pointer to the number of supplementary groups.
 * @param[out] grp_array Pointer to the array of supplementary group elements.
 * @return true on success; false on error, with the reason in @p error
 */
bool
component_parse_auth_info(std::string &error, char *auth_info, uid_t *uid, char *user, size_t user_len, gid_t *gid,
                          char *group, size_t group_len, int *amount, ocs_grp_elem_t **grp_array,
                          char *sender_name, size_t sender_name_len, char *sender_host, size_t sender_host_len) {
   DENTER(TOP_LAYER);

   if (auth_info == nullptr) {
      ocs::uti::sprintf_assign(error, SFNMAX, MSG_AUTHINFO_IS_NULL);
      DRETURN(false);
   }

   // decrypt received auth_info
   std::string auth_buffer_str;
   uid_t munge_uid{0};
   gid_t munge_gid{0};
   bool use_munge = ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE);
   if (use_munge) {
#if defined(OCS_WITH_MUNGE)
      // See the encode side above: without Munge::initialize() the function
      // pointers are null and this would be a call through nullptr.
      if (!ocs::uti::Munge::is_initialized()) {
         ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_MUNGE_NOT_INITIALIZED);
         DRETURN(false);
      }
      char *local_auth_buffer{nullptr};
      int local_len{0};
      const auto err = ocs::uti::Munge::munge_decode_func(auth_info, nullptr,
                                                          reinterpret_cast<void **>(&local_auth_buffer), &local_len,
                                                          &munge_uid, &munge_gid);
      if (err != EMUNGE_SUCCESS) {
         ocs::uti::sprintf_assign(error, MSG_UTI_MUNGE_DECODE_FAILED_S, ocs::uti::Munge::munge_strerror_func(err));
         DRETURN(false);
      }
      // the decoded buffer is malloc() memory of libmunge
      const ocs::uti::c_ptr<char> auth_buffer{local_auth_buffer};
      if (local_auth_buffer != nullptr) {
         auth_buffer_str = local_auth_buffer;
      }
#else
      ocs::uti::sprintf_assign(error, SFNMAX, MSG_GDI_BUILT_WITHOUT_MUNGE);
      DRETURN(false);
#endif
   } else {
      // Non-Munge: auth_info is only DECODED here (Encoder::decode is a reversible
      // transport encoding, not authentication). This is by design and NOT a missing
      // identity check (see CS-2345, assessed as by-design): user authentication
      // is provided by Munge, which cross-checks the authenticated uid/gid against the
      // claimed values above. TLS mode provides transport encryption and authenticates the
      // daemon (server) towards the connecting client only (auto-generated certificates, the
      // server never requests a client certificate, no per-user identity); combine
      // `security_mode tls,munge` for verified user identity.
      std::string auth_info_str(auth_info);
      if (!ocs::Encoder::decode(auth_info_str, auth_buffer_str)) {
         ocs::uti::sprintf_assign(error, SFNMAX, MSG_GDI_FAILEDTOEXTRACTAUTHINFO);
         DRETURN(false);
      }
   }

   bool ret = true;
   constexpr char separator[] = "\xff";
   // c_str(): the decoded text may hold a NUL byte, the auth info ends at it, as it always did
   ocs::uti::Tokenizer tok{auth_buffer_str.c_str(), separator};
   // the current token as a C string for sge_strlcpy()
   std::string token_buffer;
   auto next_token = tok.next();
   int pos = 0;
   while (next_token) {
      token_buffer.assign(*next_token);
      const char *const token = token_buffer.c_str();
      switch (pos) {
         case 0:
            uid_t auth_uid;
            if (ocs::uti::parse_number(token_buffer, auth_uid)) {
               if (uid != nullptr) {
                  *uid = auth_uid;
               }
               // verify that auth_info uid matches Munge uid
               if (use_munge && munge_uid != auth_uid) {
                  ocs::uti::sprintf_assign(error, MSG_UTI_MUNGE_AUTH_UID_MISMATCH_II, munge_uid, auth_uid);
                  ret = false;
               }
            } else {
               ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_UID);
               ret = false;
            }
            break;
         case 1:
            gid_t auth_gid;
            if (ocs::uti::parse_number(token_buffer, auth_gid)) {
               if (gid != nullptr) {
                  *gid = auth_gid;
               }
               // verify that auth_info gid matches Munge gid
               if (use_munge && munge_gid != auth_gid) {
                  ocs::uti::sprintf_assign(error, MSG_UTI_MUNGE_AUTH_GID_MISMATCH_II, munge_gid, auth_gid);
                  ret = false;
               }
            } else {
               ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_GID);
               ret = false;
            }
            break;
         case 2:
            if (user != nullptr) {
               sge_strlcpy(user, token, user_len);
            }
            break;
         case 3:
            if (group != nullptr) {
               sge_strlcpy(group, token, group_len);
            }
            break;
         case 4:
            if (amount != nullptr && grp_array != nullptr) {
               if (!ocs::uti::parse_number(token_buffer, *amount)) {
                  // CS-3423: was ignored before, which left the count at whatever the caller had set
                  ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_NSUP);
                  ret = false;
               } else {
                  if (*amount > 0) {
                     // The count is attacker-controlled and arrives pre-auth. Cap it at the OS
                     // supplementary-group maximum (the client builds the list from getgroups(),
                     // so this never rejects a legitimate request) before sizing the allocation -
                     // otherwise a tiny request declaring a huge count forces a multi-TB allocation
                     // (pre-auth DoS) and, on a 32-bit size_t, *amount * sizeof() wraps to an
                     // undersized buffer that the loop below overruns (CWE-789/CWE-190, CS-2346).
                     if (static_cast<uint32_t>(*amount) > sge_sysconf(SGE_SYSCONF_NGROUPS_MAX)) {
                        ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_NSUP);
                        ret = false;
                        break;
                     }
                     *grp_array = ocs::uti::c_alloc<ocs_grp_elem_t>(static_cast<size_t>(*amount));
                     if (*grp_array == nullptr) {
                        ocs::uti::sprintf_assign(error, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_NSUP);
                        ret = false;
                     }
                  } else {
                     // no error but there are no supplementary groups
                     break;
                  }
               }
            }
            break;
         default:
            // positions after the amount: first the supplementary groups, then - in Munge mode only
            // (CS-3710) - two trailing tokens, the sender program name and the sender host
            if (amount != nullptr && grp_array != nullptr) {
               // beginning from token 5 we will find the supplementary gids and group names
               int idx = (pos - 5) / 2;
               if (idx < *amount) {
                  if (pos % 2 == 1) {
                     gid_t supplementary_gid;

                     if (ocs::uti::parse_number(token_buffer, supplementary_gid)) {
                        (*grp_array)[idx].id= supplementary_gid;
                     } else {
                        ocs::uti::sprintf_assign(error, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "failed parsing gid");
                        ret = false;
                     }
                  } else {
                     sge_strlcpy((*grp_array)[idx].name, token, sizeof((*grp_array)[idx].name));
                  }
               } else if (use_munge && pos == 5 + 2 * (*amount)) {
                  if (sender_name != nullptr) {
                     sge_strlcpy(sender_name, token, sender_name_len);
                  }
               } else if (use_munge && pos == 5 + 2 * (*amount) + 1) {
                  if (sender_host != nullptr) {
                     sge_strlcpy(sender_host, token, sender_host_len);
                  }
               } else {
                  ocs::uti::sprintf_assign(error, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "too many IDs");
                  ret = false;
               }
            }
            break;
      }

      // early return if an error happens during parsing authinfo
      if (!ret) {
         break;
      }
      pos++;
      next_token = tok.next();
   }

   if (ret) {
      // beginning with v9.0.0 authinfo has to contain at least 5 token (uid, uname, git, gname, #grps)
      if (pos < 4) {
         ocs::uti::sprintf_assign(error, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "old client tried to connect");
         ret = false;
      } else if (amount != nullptr && (pos < (4 + (*amount) * 2))) {
         ocs::uti::sprintf_assign(error, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "unexpected amount of supplementary groups");
         ret = false;
      }
   }

   if (!ret) {
      // cleanup in case of errors
      if (grp_array != nullptr) {
         ocs::uti::c_free(*grp_array);
      }
   } else {
      // show information in debug output
      if (DPRINTF_IS_ACTIVE) {
         std::string dbg_msg;
         ocs_id_append(dbg_msg, *uid, user, *gid, group, *amount, *grp_array);
      }
   }

   DRETURN(ret);
}
