/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2025 HPC-Gridware GmbH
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
#include "sge_security.h"
#include "sge_string.h"
#include "sge_uidgid.h"
#include "sge_unistd.h"
#include "sge_rmon_macros.h"

#include "msg_common.h"
#include "msg_utilib.h"

#include "sge_component.h"

#include "ocs_Encoder.h"

#define MAX_LOG_BUFFER (8*1024)
#define MAX_COMP_NAME 32
#define MAX_USER_GROUP 512
#define MAX_HOSTNAME (2*1024)

typedef struct {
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
} sge_component_user_t;

#define COMPONENT_MUTEX_NAME "component_mutex"

typedef struct component_ts0_t {
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER; ///< mutex protecting the thread shared data
   sge_component_user_t users[COMPONENT_NUM_USERS];   ///< user specific information
   component_user_type_t current_user = COMPONENT_START_USER;  ///< the current user, index into the users array
   bool hosts_initialized = false;
   char qualified_hostname[MAX_HOSTNAME]; ///< Qualified hostname.
   char unqualified_hostname[MAX_HOSTNAME]; ///< Unqualified hostname.
} sge_component_ts0_t;

sge_component_ts0_t component_ts0_data{};

typedef struct {
   char log_buffer[MAX_LOG_BUFFER]; ///< Log buffer for storing log messages.
   int thread_id; ///< Thread ID.
   char thread_name[MAX_COMP_NAME]; ///< Name of the thread.

   int component_id; ///< Component ID.
   char component_name[MAX_COMP_NAME]; ///< Name of the component.

   bool qmaster_internal; ///< Flag indicating if the component is qmaster internal.
   bool daemonized; ///< Flag indicating if the component is daemonized.
   sge_exit_func_t exit_func; ///< Exit function.
} sge_component_tl0_t;

static pthread_once_t component_once = PTHREAD_ONCE_INIT;
static pthread_key_t sge_component_tl0_key;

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

/**
 * \brief Set the component ID.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] component_id Component ID to set.
 */
static void set_component_id(sge_component_tl0_t *tl, int component_id) {
   tl->component_id = component_id;
}

/**
 * \brief Set the component name.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] component_name Component name to set.
 */
static void set_component_name(sge_component_tl0_t *tl, const char *component_name) {
   if (component_name != nullptr) {
      strncpy(tl->component_name, component_name, sizeof(tl->component_name)-1);
   }
}

/**
 * \brief Set the daemonized flag.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] daemonized Daemonized flag to set.
 */
static void set_daemonized(sge_component_tl0_t *tl, bool daemonized) {
   tl->daemonized = daemonized;
}

/**
 * \brief Set the exit function.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] exit_func Exit function to set.
 */
static void set_exit_func(sge_component_tl0_t *tl, sge_exit_func_t exit_func) {
   tl->exit_func = exit_func;
}

/**
 * \brief Set the group ID.
 *
 * \param[in] user Pointer to the currently active user structure.
 * \param[in] gid Group ID to set.
 */
static void set_gid(sge_component_user_t *user, gid_t gid) {
   user->gid = gid;
}

/**
 * \brief Set the group name.
 *
 * \param[in] user Pointer to the currently active user structure.
 * \param[in] group_name Group name to set.
 */
static void set_group_name(sge_component_user_t *user, const char *group_name) {
   strncpy(user->groupname, group_name, sizeof(user->groupname) - 1);
}

/**
 * \brief Set the qualified hostname.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] qualified_hostname Qualified hostname to set.
 * \note expects the component_ts0_data mutex to be locked
 */
static void set_qualified_hostname(const char *qualified_hostname) {
   if (qualified_hostname != nullptr) {
      sge_strlcpy(component_ts0_data.qualified_hostname, qualified_hostname, sizeof(component_ts0_data.qualified_hostname));
   }
}

/**
 * \brief Set the qmaster internal flag.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] qmaster_internal Qmaster internal flag to set.
 */
static void set_qmaster_internal(sge_component_tl0_t *tl, bool qmaster_internal) {
   tl->qmaster_internal = qmaster_internal;
}

/**
 * \brief Set the supplementary groups.
 *
 * \param[in] user Pointer to the currently active user structure.
 * \param[in] amount Number of supplementary groups.
 * \param[in] grp_array Array of supplementary group elements.
 */
static void set_supplementray_groups(sge_component_user_t *user, int amount, ocs_grp_elem_t *grp_array) {
   user->amount = amount;
   user->grp_array = grp_array;
}

/**
 * \brief Set the thread name.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] thread_name Thread name to set.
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
 * \brief Set the user ID.
 *
 * \param[in] user Pointer to the currently active user structure.
 * \param[in] uid User ID to set.
 */
static void set_uid(sge_component_user_t *user, uid_t uid) {
   user->uid = uid;
}

/**
 * \brief Set the unqualified hostname.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 * \param[in] unqualified_hostname Unqualified hostname to set.
 * \note expects the component_ts0_data mutex to be locked
 */
static void set_unqualified_hostname(const char *unqualified_hostname) {
   if (unqualified_hostname != nullptr) {
      sge_strlcpy(component_ts0_data.unqualified_hostname, unqualified_hostname, sizeof(component_ts0_data.unqualified_hostname));
   }
}

/**
 * \brief Set the username.
 *
 * \param[in] user Pointer to the currently active user structure.
 * \param[in] username Username to set.
 */
static void set_username(sge_component_user_t *user, const char *username) {
   strncpy(user->username, username, sizeof(user->username)-1);
}

/**
 * \brief The auth_info string of a user slot, created on first use.
 *
 * See sge_component_user_t: these are pointers so that the enclosing global
 * has no destructor to be registered - and run - once per loaded module.
 *
 * \param[in,out] s the member to return, allocated when still nullptr
 * \return reference to the string
 *
 * \note the caller needs to hold the component mutex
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
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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

   // shared by both lookups, allocated by the first one
   char *buffer = nullptr;
   size_t buffer_size = 0;
   char message[MAX_STRING_SIZE];
   DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);

   struct passwd pw_entry{};
   int lookup_error = 0;
   const struct passwd *pw = component_getpwuid_func(uid, &pw_entry, &buffer, &buffer_size, MAX_NIS_RETRIES,
                                                     &lookup_error);
   if (pw != nullptr && pw->pw_name != nullptr) {
      set_username(user, pw->pw_name);
   } else {
      if (lookup_error != 0) {
         snprintf(message, sizeof(message), MSG_UIDGID_GETPWUIDFAILED_uS, uid,
                  sge_strerror(lookup_error, &dstr_error));
      } else {
         snprintf(message, sizeof(message), MSG_UIDGID_UIDUNKNOWN_u, uid);
      }
      log.add(LOG_ERR, message);
      log.add_fatal();
      set_username(user, "");
   }

   // a group with an empty name counts as unknown, as in sge_getgrgid_r()
   struct group gr_entry{};
   lookup_error = 0;
   const struct group *gr = component_getgrgid_func(gid, &gr_entry, &buffer, &buffer_size, MAX_NIS_RETRIES,
                                                    &lookup_error);
   if (gr != nullptr && gr->gr_name != nullptr && gr->gr_name[0] != '\0') {
      set_group_name(user, gr->gr_name);
   } else {
      snprintf(message, sizeof(message), MSG_UIDGID_GETGRGIDFAILED_gS, gid,
               lookup_error != 0 ? sge_strerror(lookup_error, &dstr_error) : "no such group");
      log.add(LOG_ERR, message);
      log.add_fatal();
      set_group_name(user, "");
   }
   sge_free(&buffer);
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
 * The caller needs to hold the component mutex.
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
   char err_buf[MAX_STRING_SIZE];
   err_buf[0] = '\0';
   int amount_l = 0;
   ocs_grp_elem_t *grp_array_l = nullptr;
   const bool lret = component_get_groups_func(&amount_l, &grp_array_l, err_buf, sizeof(err_buf));
   set_supplementray_groups(user, amount_l, grp_array_l);
   user->supplementary_grp_initialized = true;
   if (!lret) {
      err_str = err_buf;
   }
   return lret;
}

/**
 * \brief Destroy the thread shared user specific data.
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
      sge_free(&component_ts0_data.users[user_type].grp_array);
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
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   component_gethostbyname_func = func != nullptr ? func : sge_gethostbyname;
   component_ts0_data.hosts_initialized = false;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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
 * @param[out] unqualified_hostname receives the unqualified name; left alone when sge_dirname() finds none
 *
 * @return nothing
 */
static void
component_resolve_hosts(std::string &qualified_hostname, std::string &unqualified_hostname) {
   // setup short and long hostnames
   char tmp_str[CL_MAXHOSTNAMELEN + 1];
   /* Fetch hostnames */
   if (gethostname(tmp_str, CL_MAXHOSTNAMELEN) != 0) {
      component_hosts_fatal();
   }
   struct hostent *hent = component_gethostbyname_func(tmp_str, nullptr);
   if (hent == nullptr) {
      component_hosts_fatal();
   }
   qualified_hostname = hent->h_name;
   char *s = sge_dirname(hent->h_name, '.');
   if (s != nullptr) {
      unqualified_hostname = s;
   }
   sge_free(&s);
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
      s = sge_dirname(hent2->h_name, '.');
      if (s != nullptr) {
         unqualified_hostname = s;
      }
      sge_free(&s);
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

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   const bool initialized = component_ts0_data.hosts_initialized;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   if (initialized) {
      return;
   }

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

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   if (!component_ts0_data.hosts_initialized) {
      set_qualified_hostname(qualified_hostname.c_str());
      if (!unqualified_hostname.empty()) {
         set_unqualified_hostname(unqualified_hostname.c_str());
      }
      component_ts0_data.hosts_initialized = true;
   }
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   component_ts0_init_user(log);
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();
}

/**
 * \brief Destroy the thread shared data.
 *
 * The function shall be called in the component's exit function.
 */
void component_ts0_destroy() {
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

   for (int i = COMPONENT_FIRST_USER; i < COMPONENT_NUM_USERS; i++) {
      component_ts0_destroy_user(component_user_type_t(i));
   }

   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
}

/**
 * \brief Destroy the thread-local component structure.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 */
static void component_tl0_destroy(void *tl) {
   auto _tl = (sge_component_tl0_t *) tl;

   // wrapping structure
   sge_free(&_tl);
}

/**
 * \brief Initialize the thread-local component structure.
 *
 * \param[in] tl Pointer to the thread-local component structure.
 */
static void component_tl0_init(sge_component_tl0_t *tl) {
   bool rmon_enabled = rmon_is_enabled();
   if (rmon_enabled) {
      rmon_disable();
   }
   static bool already_shown = false;
   memset(tl, 0, sizeof(sge_component_tl0_t));

   // some default values
   set_component_id(tl, -1);
   set_component_name(tl, "unknown");
   set_thread_name(tl, "unknown");
   set_daemonized(tl, false);
   set_qmaster_internal(tl, false);

   if (!already_shown) {
      //component_component_log(tl);
      already_shown = true;
   }

   if (rmon_enabled) {
      rmon_enable();
   }
}

/**
 * \brief Initialize the thread-local key for the component structure.
 */
static void component_thread_local_once_init() {
   pthread_key_create(&sge_component_tl0_key, component_tl0_destroy);
}

/**
 * \brief Initialize the component for multi-threading.
 */
static void component_mt_init() {
   pthread_once(&component_once, component_thread_local_once_init);
}

/**
 * \brief Class to initialize the component for multi-threading.
 */
class ComponentThreadInit {
public:
   /**
    * \brief Constructor that initializes the component for multi-threading.
    */
   ComponentThreadInit() {
      component_mt_init();
   }
};

/**
 * \brief Static instance to ensure the constructor is called, initializing the pthread key.
 * \note Although not used, the constructor call has the side effect to initialize the pthread key, so do not delete.
 */
static ComponentThreadInit component_component_obj{};

/**
 * \brief Check if the component is daemonized.
 *
 * \return True if the component is daemonized, false otherwise.
 */
bool component_is_daemonized() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->daemonized;
}

/**
 * \brief Get the component ID.
 *
 * \return The component ID.
 */
int component_get_component_id() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->component_id;
}

/**
 * \brief Get the component name.
 *
 * \return The component name.
 */
const char *component_get_component_name() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->component_name;
}

/**
 * \brief Get the exit function.
 *
 * \return The exit function.
 */
sge_exit_func_t component_get_exit_func() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->exit_func;
}

/**
 * \brief Get the group ID.
 *
 * \return The group ID.
 */
gid_t component_get_gid() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const gid_t ret = user->gid;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();

   return ret;
}

/**
 * \brief Get the group name.
 *
 * \return The group name.
 */
const char *component_get_groupname() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const char *ret = user->groupname;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();

   return ret;
}

/**
 * \brief Get the log buffer.
 *
 * \return Pointer to the log buffer.
 */
char *component_get_log_buffer() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->log_buffer;
}

/**
 * \brief Get the size of the log buffer.
 *
 * \return The size of the log buffer.
 */
size_t component_get_log_buffer_size() {
   return MAX_LOG_BUFFER;
}

/**
 * \brief Get the qualified hostname.
 *
 * \return The qualified hostname.
 */
const char *component_get_qualified_hostname() {
   // CS-3499: resolved without holding the mutex, the resolver logs; sge_log() itself asks for the host name
   component_ensure_hosts_initialized();

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   const char *qualified_hostname = component_ts0_data.qualified_hostname;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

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

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   // Lazy initialize of supplementary groups.
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->supplementary_grp_initialized) {
      groups_read = component_ts0_init_supplementary_groups(err_str);
   }

   // Pass values to caller
   *amount = user->amount;
   *grp_array = user->grp_array;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

   if (!groups_read) {
      ERROR(SFNMAX, err_str.c_str());
   }
}

/**
 * \brief Get the thread ID.
 *
 * \return The thread ID.
 */
int component_get_thread_id() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->thread_id;
}

/**
 * \brief Get the thread name.
 *
 * \return The thread name.
 */
const char *component_get_thread_name() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->thread_name;
}

/**
 * \brief Get the user ID.
 *
 * \return The user ID.
 */
uid_t component_get_uid() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const uid_t ret = user->uid;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();

   return ret;
}

/**
 * \brief Get the unqualified hostname.
 *
 * \return The unqualified hostname.
 */
const char *component_get_unqualified_hostname() {
   // CS-3499: resolved without holding the mutex, the resolver logs; sge_log() itself asks for the host name
   component_ensure_hosts_initialized();

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   const char *unqualified_hostname = component_ts0_data.unqualified_hostname;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

   return unqualified_hostname;
}

/**
 * \brief Get the username.
 *
 * \return The username.
 */
const char *component_get_username() {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   sge_component_user_t *user = &component_ts0_data.users[component_ts0_data.current_user];
   if (!user->user_initialized) {
      component_ts0_init_user(log);
   }
   const char *ret = user->username;
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();

   return ret;
}

/**
 * \brief Check if the component is qmaster internal.
 *
 * \return True if the component is qmaster internal, false otherwise.
 */
bool component_is_qmaster_internal() {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   return tl->qmaster_internal;
}

/**
 * \brief Set the component ID and name.
 *
 * \param[in] component_id Component ID to set.
 */
void component_set_component_id(int component_id) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_component_id(tl, component_id);
   set_component_name(tl, prognames[component_id]);
}

/**
 * \brief Set the daemonized flag.
 *
 * \param[in] daemonized Daemonized flag to set.
 */
void component_set_daemonized(bool daemonized) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_daemonized(tl, daemonized);
}

/**
 * \brief Set the exit function.
 *
 * \param[in] exit_func Exit function to set.
 */
void component_set_exit_func(sge_exit_func_t exit_func) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_exit_func(tl, exit_func);
}

/**
 * \brief Set the qmaster internal flag.
 *
 * \param[in] qmaster_internal Qmaster internal flag to set.
 */
void component_set_qmaster_internal(bool qmaster_internal) {
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);
   set_qmaster_internal(tl, qmaster_internal);
}

/**
 * \brief Set the qualified hostname.
 *
 * \param[in] qualified_hostname Qualified hostname to set.
 *
 * \return nothing
 */
void component_set_qualified_hostname(const char *qualified_hostname) {
   // CS-3499: resolved without holding the mutex, the resolver logs
   component_ensure_hosts_initialized();

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   set_qualified_hostname(qualified_hostname);
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
}

/**
 * \brief Set the thread ID.
 *
 * \param[in] thread_id Thread ID to set.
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
   GET_SPECIFIC(sge_component_tl0_t, tl, component_tl0_init, sge_component_tl0_key);

   DENTER(TOP_LAYER);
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
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

   DRETURN_VOID;
}

/**
 * \brief Set the current user type.
 *
 * Sets the current user type. This can be the start user or the admin user.
 * The function is currently only called in sge_execd which does a user switch
 * between the start user (root) and the admin user.
 *
 * \param[in] type The user Type to set (COMPONENT_START_USER or COMPONENT_ADMIN_USER).
 *
 * \return nothing
 */
void
component_set_current_user_type(component_user_type_t type) {
   // CS-3499: the errors of the user lookup are logged after the mutex is released
   DeferredLog log;
   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   if (type >= COMPONENT_FIRST_USER && type < COMPONENT_NUM_USERS) {
      component_ts0_data.current_user = type;
      if (!component_ts0_data.users[type].user_initialized) {
         component_ts0_init_user(log);
      }
   }
   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
   log.flush();
}

/**
 * \brief Get an authentification information string for the current user.
 *
 * Returns a string containing the user ID, group ID, username, groupname and supplementary groups.
 * It is encrypted, either by a simple custom encryption or by Munge.
 * The custom encryption is generated once and is cached, as it will never change.
 * For Munge authentication a new certificate is generated for every call.
 *
 * It is in the responsibility of the caller to free the returned string.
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
   dstring error_dstr = DSTRING_INIT;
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

   sge_mutex_lock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);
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
      if (fake_uid != nullptr) {
         uid = atoi(fake_uid);
      }
      const char *fake_gid = sge_getenv("SGE_DEBUG_FAKE_GID");
      if (fake_gid != nullptr) {
         gid = atoi(fake_gid);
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
         sge_dstring_sprintf(&error_dstr, SFNMAX, MSG_UTI_MUNGE_NOT_INITIALIZED);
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
            sge_dstring_sprintf(&error_dstr, MSG_UTI_MUNGE_ENCODE_FAILED_S, ocs::uti::Munge::munge_strerror_func(err));
         } else {
            ret = munge_auth_info;
         }
      }
#else
      sge_dstring_sprintf(&error_dstr, SFNMAX, MSG_GDI_BUILT_WITHOUT_MUNGE);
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

   sge_mutex_unlock(COMPONENT_MUTEX_NAME, __func__, __LINE__, &component_ts0_data.mutex);

   if (sge_dstring_strlen(&error_dstr) > 0) {
      log.add(LOG_ERR, sge_dstring_get_string(&error_dstr));
   }
   sge_dstring_free(&error_dstr);
   // aborts the process when the user could not be looked up, ret is not returned then
   log.flush();

   DRETURN(ret);
}

/**
 * \brief Parse the authentication information string.
 *
 * Parses a given authentication information string and extracts the user ID, group ID, username, groupname and supplementary groups.
 * It can either be encrypted by a simple custom encryption or by Munge.
 *
 * Should errors occur, the function returns false and an error message.
 *
 * \param[in] error_dstr Pointer to a dstring for storing an error message.
 * \param[in] auth_info Authentication information string to parse.
 * \param[out] uid Pointer to the user ID.
 * \param[out] user Pointer to the username.
 * \param[in] user_len Length of the username buffer.
 * \param[out] gid Pointer to the group ID.
 * \param[out] group Pointer to the groupname.
 * \param[in] group_len Length of the groupname buffer.
 * \param[out] amount Pointer to the number of supplementary groups.
 * \param[out] grp_array Pointer to the array of supplementary group elements.
 */
bool
component_parse_auth_info(dstring *error_dstr, char *auth_info, uid_t *uid, char *user, size_t user_len, gid_t *gid, char *group, size_t group_len, int *amount, ocs_grp_elem_t **grp_array, char *sender_name, size_t sender_name_len, char *sender_host, size_t sender_host_len) {
   DENTER(TOP_LAYER);

   if (auth_info == nullptr) {
      sge_dstring_sprintf(error_dstr, SFNMAX, MSG_AUTHINFO_IS_NULL);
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
         sge_dstring_sprintf(error_dstr, SFNMAX, MSG_UTI_MUNGE_NOT_INITIALIZED);
         DRETURN(false);
      }
      char *local_auth_buffer{nullptr};
      int local_len{0};
      const auto err = ocs::uti::Munge::munge_decode_func(auth_info, nullptr,
                                                          reinterpret_cast<void **>(&local_auth_buffer), &local_len,
                                                          &munge_uid, &munge_gid);
      if (err != EMUNGE_SUCCESS) {
         sge_dstring_sprintf(error_dstr, MSG_UTI_MUNGE_DECODE_FAILED_S, ocs::uti::Munge::munge_strerror_func(err));
         DRETURN(false);
      }
      auth_buffer_str = local_auth_buffer;
      sge_free(&local_auth_buffer);
#else
      sge_dstring_sprintf(error_dstr, SFNMAX, MSG_GDI_BUILT_WITHOUT_MUNGE);
      DRETURN(false);
#endif
   } else {
      // Non-Munge: auth_info is only DECODED here (Encoder::decode is a reversible
      // transport encoding, not authentication). This is by design and NOT a missing
      // identity check (see CS-2345, assessed as by-design): in standard builds user
      // authentication is provided by Munge, which cross-checks the authenticated uid/gid against the
      // claimed values above. TLS mode provides transport encryption and authenticates the
      // daemon towards the client only (auto-generated certificates, no client or per-user
      // identity); combine `tls` + `munge` for verified user identity.
      std::string auth_info_str(auth_info);
      if (!ocs::Encoder::decode(auth_info_str, auth_buffer_str)) {
         sge_dstring_sprintf(error_dstr, SFNMAX, MSG_GDI_FAILEDTOEXTRACTAUTHINFO);
         DRETURN(false);
      }
   }

   bool ret = true;
   saved_vars_s *context = nullptr;
   constexpr char separator[] = "\xff";
   const char *token;
   const char *next_token = sge_strtok_r(auth_buffer_str.c_str(), separator, &context);
   int pos = 0;
   // CS-3710: in Munge mode two extra tokens follow the supplementary groups: the sender program
   // name and the sender host. The leading tokens (uid, gid, user, group, amount, groups) keep their
   // positions, so the non-Munge format is unchanged.
   constexpr int amount_pos = 4;
   constexpr int supp_base = 5;
   while ((token = next_token) != nullptr) {
      switch (pos) {
         case 0:
            uid_t auth_uid;
            if (sscanf(token, uid_t_fmt, &auth_uid) == 1) {
               if (uid != nullptr) {
                  *uid = auth_uid;
               }
               // verify that auth_info uid matches Munge uid
               if (use_munge && munge_uid != auth_uid) {
                  sge_dstring_sprintf(error_dstr, MSG_UTI_MUNGE_AUTH_UID_MISMATCH_II, munge_uid, auth_uid);
                  ret = false;
               }
            } else {
               sge_dstring_sprintf(error_dstr, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_UID);
               ret = false;
            }
            break;
         case 1:
            gid_t auth_gid;
            if (sscanf(token, gid_t_fmt, &auth_gid) == 1) {
               if (gid != nullptr) {
                  *gid = auth_gid;
               }
               // verify that auth_info gid matches Munge gid
               if (use_munge && munge_gid != auth_gid) {
                  sge_dstring_sprintf(error_dstr, MSG_UTI_MUNGE_AUTH_GID_MISMATCH_II, munge_gid, auth_gid);
                  ret = false;
               }
            } else {
               sge_dstring_sprintf(error_dstr, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_GID);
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
               if (sscanf(token, "%d", amount) == 1) {
                  if (*amount > 0) {
                     // The count is attacker-controlled and arrives pre-auth. Cap it at the OS
                     // supplementary-group maximum (the client builds the list from getgroups(),
                     // so this never rejects a legitimate request) before sizing the allocation -
                     // otherwise a tiny request declaring a huge count forces a multi-TB sge_malloc
                     // (pre-auth DoS) and, on a 32-bit size_t, *amount * sizeof() wraps to an
                     // undersized buffer that the loop below overruns (CWE-789/CWE-190, CS-2346).
                     if (static_cast<uint32_t>(*amount) > sge_sysconf(SGE_SYSCONF_NGROUPS_MAX)) {
                        sge_dstring_sprintf(error_dstr, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_NSUP);
                        ret = false;
                        break;
                     }
                     const size_t size = static_cast<size_t>(*amount) * sizeof(ocs_grp_elem_t);
                     *grp_array = reinterpret_cast<ocs_grp_elem_t *>(sge_malloc(size));
                     if (*grp_array == nullptr) {
                        sge_dstring_sprintf(error_dstr, SFNMAX, MSG_UTI_UNABLE_TO_EXTRACT_NSUP);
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
               int idx = (pos - supp_base) / 2;
               if (idx < *amount) {
                  if ((pos - supp_base) % 2 == 0) {
                     gid_t supplementary_gid;

                     if (sscanf(token, gid_t_fmt, &supplementary_gid) == 1) {
                        (*grp_array)[idx].id = supplementary_gid;
                     } else {
                        sge_dstring_sprintf(error_dstr, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "failed parsing gid");
                        ret = false;
                     }
                  } else {
                     sge_strlcpy((*grp_array)[idx].name, token, sizeof((*grp_array)[idx].name));
                  }
               } else if (use_munge && pos == supp_base + 2 * (*amount)) {
                  if (sender_name != nullptr) {
                     sge_strlcpy(sender_name, token, sender_name_len);
                  }
               } else if (use_munge && pos == supp_base + 2 * (*amount) + 1) {
                  if (sender_host != nullptr) {
                     sge_strlcpy(sender_host, token, sender_host_len);
                  }
               } else {
                  sge_dstring_sprintf(error_dstr, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "too many IDs");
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
      next_token = sge_strtok_r(nullptr, separator, &context);
   }
   sge_free_saved_vars(context);

   if (ret) {
      // beginning with v9.0.0 authinfo has to contain at least uid, uname, gid, gname, #grps (and,
      // in Munge mode, the sender program name and host before #grps) - CS-3710
      if (pos < amount_pos) {
         sge_dstring_sprintf(error_dstr, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "old client tried to connect");
         ret = false;
      } else if (amount != nullptr && (pos < (amount_pos + (*amount) * 2))) {
         sge_dstring_sprintf(error_dstr, MSG_UTI_UNABLE_TO_EXTRACT_SUP_S, "unexpected amount of supplementary groups");
         ret = false;
      }
   }

   if (!ret) {
      // cleanup in case of errors
      sge_free(grp_array);
   } else {
      // show information in debug output
      if (DPRINTF_IS_ACTIVE) {
         dstring dbg_msg = DSTRING_INIT;
         ocs_id2dstring(&dbg_msg, *uid, user, *gid, group, *amount, *grp_array);
         sge_dstring_free(&dbg_msg);
      }
   }

   DRETURN(ret);
}
