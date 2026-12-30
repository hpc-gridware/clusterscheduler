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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Host name resolving, comparison and the host name cache
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>
#include <pthread.h>
#include <fnmatch.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>

#include "ocs_Bootstrap.h"
#include "ocs_Pattern.h"

#if defined(SGE_MT)
#include <pthread.h>
#endif

#include "uti/msg_utilib.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge.h"

/// how often a name service lookup is retried before giving up
#define SGE_MAXNISRETRY 5

#ifndef h_errno
/// resolver error code, declared here when the platform headers do not
extern int h_errno;
#endif

/// trace hook provided by the commlib
extern void trace(char *);

static pthread_mutex_t get_qmaster_port_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t get_execd_port_mutex = PTHREAD_MUTEX_INITIALIZER;

static struct servent *sge_getservbyname_r(struct servent *se_result, const char *service, char *buffer, size_t size) {
   struct servent *se;

   int nisretry = SGE_MAXNISRETRY;
   while (nisretry--) {
/*******************************************************************************
 * TODO:
 * Whoever extends this function to account for other architectures,
 * DO NOT base the ifdef's on architecture names.  Instead, use the format:
 * GETSERVBYNAM_R<num_args>.  For example, instead of "LINUX" below, you
 * should use "GETSERVBYNAM_R6".  For architectures without a reentrant
 * version of the function, use "GETSERVBYNAM_M" and use locks to make it MT
 * safe.  This will require that you update aimk to include the correct defines
 * for each architecture.
 ******************************************************************************/
#if defined(LINUX)
      if (getservbyname_r(service, "tcp", se_result, buffer, size, &se) != 0)
         se = nullptr;
#elif defined(SOLARIS)
      se = getservbyname_r(service, "tcp", se_result, buffer, size);
#else
      se = getservbyname(service, "tcp");
#endif
      if (se != nullptr) {
         return se;
      } else {
         sleep(1);
      }
   }

   return nullptr;
}

/// seconds a cached port is used before it is resolved again
#define SGE_PORT_CACHE_TIMEOUT 60*10   /* 10 Min. */

/**
 * @brief The port number of an environment variable, parsed strictly (CS-3438)
 *
 * atoi() took "6444x" as 6444. A value that is not one number from 1 to 65535 gives -1, so that the port is
 * looked up in the services database, as 0 did before; a value that is not empty is reported as a warning.
 *
 * @param name the name of the variable, for the message
 * @param value the value of the variable
 * @return the port, -1 if @p value is no port number
 */
static int
parse_env_port(const char *const name, const char *const value) {
   DENTER(GDI_LAYER);
   int port = -1;
   if (!ocs::uti::parse_number(value, port) || port <= 0 || port > 65535) {
      if (*value != '\0') {
         WARNING(MSG_UTI_ENV_NOT_A_PORT_SS, name, value);
      }
      port = -1;
   }
   DRETURN(port);
}

/**
 * @brief TCP port qmaster listens on
 *
 * Taken from the environment variable `SGE_QMASTER_PORT` when set, otherwise from the entry "sge_qmaster" of the
 * services database. The result is cached and refreshed every 10 minutes. If a refresh fails, the cached port is
 * used further on; without a cached port the process exits.
 *
 * @param[out] from_services set to true when the value came from the services
 *             database rather than the environment; may be nullptr
 * @return the port number
 */
int sge_get_qmaster_port(bool *from_services) {
   DENTER(GDI_LAYER);

   char *port = nullptr;
   int int_port = -1;

   struct timeval now;
   static long next_timeout = 0;
   static int cached_port = -1;
   static bool is_port_from_services_file = false;

   ocs::uti::ScopedMutex guard("get_qmaster_port_mutex", &get_qmaster_port_mutex);

   /* check for reresolve timeout */
   gettimeofday(&now, nullptr);

   if (next_timeout > 0) {
      DPRINTF("reresolve port timeout in %ld\n", next_timeout - now.tv_sec);
   }

   /* get port from cache when next_timeout for re-resolving is not reached */
   if (cached_port >= 0 && next_timeout > now.tv_sec) {
      int_port = cached_port;
      if (from_services != nullptr) {
         *from_services = is_port_from_services_file;
      }
      DPRINTF("returning cached port value: %d\n", int_port);
      guard.unlock();
      DRETURN(int_port);
   }

   /* get port from environment variable SGE_QMASTER_PORT */
   port = getenv("SGE_QMASTER_PORT");
   if (port != nullptr) {
      int_port = parse_env_port("SGE_QMASTER_PORT", port);
      is_port_from_services_file = false;
   }

   /* get port from services file */
   if (int_port <= 0) {
      char buffer[2048];
      struct servent se_result;
      struct servent *se_help = nullptr;

      se_help = sge_getservbyname_r(&se_result, "sge_qmaster", buffer, sizeof(buffer));
      if (se_help != nullptr) {
         int_port = ntohs(se_help->s_port);
         if (int_port > 0) {
            /* we found a port in the services */
            is_port_from_services_file = true;
            if (from_services != nullptr) {
               *from_services = is_port_from_services_file;
            }
         }
      }
   }

   if (int_port <= 0) {
      ERROR(MSG_UTI_CANT_GET_ENV_OR_PORT_SS, "SGE_QMASTER_PORT", "sge_qmaster");
      if (cached_port > 0) {
         WARNING(MSG_UTI_USING_CACHED_PORT_SI, "sge_qmaster", cached_port);
         int_port = cached_port;
      } else {
         guard.unlock();
         sge_exit(1);
      }
   } else {
      /* set new timeout time */
      gettimeofday(&now, nullptr);
      next_timeout = now.tv_sec + SGE_PORT_CACHE_TIMEOUT;

      /* set new port value */
      cached_port = int_port;
   }

   guard.unlock();

   DRETURN(int_port);
}

/**
 * @brief TCP port execd listens on
 *
 * Taken from the environment variable `SGE_EXECD_PORT` when set, otherwise from the entry "sge_execd" of the
 * services database. The result is cached and refreshed every 10 minutes. If a refresh fails, the cached port is
 * used further on; without a cached port the process exits.
 *
 * @return the port number
 */
int sge_get_execd_port() {
   DENTER(TOP_LAYER);

   char *port = nullptr;
   int int_port = -1;

   struct timeval now;
   static long next_timeout = 0;
   static int cached_port = -1;

   ocs::uti::ScopedMutex guard("get_execd_port_mutex", &get_execd_port_mutex);

   /* check for reresolve timeout */
   gettimeofday(&now, nullptr);

   if (next_timeout > 0) {
      DPRINTF("reresolve port timeout in %ld\n", next_timeout - now.tv_sec);
   }
   if (cached_port >= 0 && next_timeout > now.tv_sec) {
      int_port = cached_port;
      DPRINTF("returning cached port value: %d\n", int_port);
      guard.unlock();
      DRETURN(int_port);
   }

   port = getenv("SGE_EXECD_PORT");
   if (port != nullptr) {
      int_port = parse_env_port("SGE_EXECD_PORT", port);
   }

   /* get port from services file */
   if (int_port <= 0) {
      char buffer[2048];
      struct servent se_result;
      struct servent *se_help = nullptr;

      se_help = sge_getservbyname_r(&se_result, "sge_execd", buffer, sizeof(buffer));
      if (se_help != nullptr) {
         int_port = ntohs(se_help->s_port);
      }
   }

   if (int_port <= 0) {
      ERROR(MSG_UTI_CANT_GET_ENV_OR_PORT_SS, "SGE_EXECD_PORT", "sge_execd");
      if (cached_port > 0) {
         WARNING(MSG_UTI_USING_CACHED_PORT_SI, "sge_execd", cached_port);
         int_port = cached_port;
      } else {
         guard.unlock();
         sge_exit(1);
      }
   } else {
      /* set new timeout time */
      gettimeofday(&now, nullptr);
      next_timeout = now.tv_sec + SGE_PORT_CACHE_TIMEOUT;

      /* set new port value */
      cached_port = int_port;
   }

   guard.unlock();

   DRETURN(int_port);

}

/* this globals are used for profiling */
unsigned long gethostbyname_calls = 0;   ///< number of `gethostbyname` calls made
unsigned long gethostbyname_sec = 0;     ///< seconds spent in `gethostbyname`
unsigned long gethostbyaddr_calls = 0;   ///< number of `gethostbyaddr` calls made
unsigned long gethostbyaddr_sec = 0;     ///< seconds spent in `gethostbyaddr`


#ifdef GETHOSTBYNAME_M
/* guards access to the non-MT-safe gethostbyname system call */
static pthread_mutex_t hostbyname_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

#ifdef GETHOSTBYADDR_M
/* guards access to the non-MT-safe gethostbyaddr system call */
static pthread_mutex_t hostbyaddr_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

/// seconds a resolver call may block before it is reported as slow
#define MAX_RESOLVER_BLOCKING 15

/**
 * @brief Gethostbyname() wrapper
 *
 * Wraps #sge_gethostbyname and retries up to #MAX_NIS_RETRIES times if the
 * host is not found. The resolver error code is discarded; use
 * #sge_gethostbyname directly if it is needed.
 *
 * The returned host carries an SGE aliased hostname.
 *
 * If possible (libcomm linked) use `getuniquehostname()`,
 * `HostResolve::cached_by_name()` or `HostResolve::gethostname()` from commlib.
 *
 * @param name host name to resolve
 * @return the resolved host, or nullptr. Release it with #sge_free_hostent
 *         — the `char **` array lists inside `struct hostent` included
 *
 * @note MT-NOTE: see sge_gethostbyname()
 */
struct hostent *sge_gethostbyname_retry(
        const char *name
) {
   DENTER(TOP_LAYER);

   int i;
   struct hostent *he;

   if (!name || name[0] == '\0') {
      DPRINTF("hostname to resolve is nullptr or has zero length\n");
      DRETURN(nullptr);
   }

   he = sge_gethostbyname(name, nullptr);
   if (he == nullptr) {
      for (i = 0; i < MAX_NIS_RETRIES && he == nullptr; i++) {
         DPRINTF("Couldn't resolve hostname %s\n", name);
         sleep(1);
         he = sge_gethostbyname(name, nullptr);
      }
   }

   DRETURN(he);
}

/**
 * @brief Gethostbyname() wrapper
 *
 * Wrapps gethostbyname() function calls, measures time spent
 * in gethostbyname() and logs when very much time has passed.
 *
 * return value must be released by function caller (don't forget the
 * char* array lists inside of struct hostent)
 *
 * If possible (libcomm linked) use getuniquehostname() or
 * HostResolve::cached_by_name() or HostResolve::gethostname() from libcomm.
 *
 * This will return an sge aliased hostname.
 *
 * @param name host name to resolve
 * @param[out] system_error_retval receives the resolver error code; may be nullptr
 * @return the resolved host, or nullptr. Release it with #sge_free_hostent
 *
 * @note MT-NOTE: sge_gethostbyname() is MT safe
 *       MT-NOTE: sge_gethostbyname() uses a mutex to guard access to the
 *       MT-NOTE: gethostbyname() system call on all platforms other than Solaris,
 *       MT-NOTE: Linux and MacOS 10.2 and greater.  Therefore,
 *       MT-NOTE: except on the aforementioned platforms, MT calls to
 *       MT-NOTE: gethostbyname() must go through sge_gethostbyname() to be MT safe.
 */
struct hostent *sge_gethostbyname(const char *name, int *system_error_retval) {
   DENTER(GDI_LAYER);

   struct hostent *he = nullptr;
   int l_errno = 0;

   /* This method goes to great lengths to slip a reentrant gethostbyname into
    * the code without making changes to the rest of the source base.  That
    * basically means that we have to make some redundant copies to
    * return to the caller.  This method doesn't appear to be highly utilized,
    * so that's probably ok.  If it's not ok, the interface can be changed
    * later. */

   time_t now = time(nullptr);
   gethostbyname_calls++;       /* profiling */

#ifdef GETHOSTBYNAME_R6
#define SGE_GETHOSTBYNAME_FOUND
   /* This is for Linux */
   DPRINTF (("Getting host by name - Linux\n"));
   {
      struct hostent re;
      char buffer[4096];

      /* No need to malloc he because it will end up pointing to re. */
      gethostbyname_r(name, &re, buffer, 4096, &he, &l_errno);

      /* Since re contains pointers into buffer, and both re and the buffer go
       * away when we exit this code block, we make a deep copy to return. */
      /* Yes, I do mean to check if he is nullptr and then copy re!  No, he
       * doesn't need to be freed first. */
      if (he != nullptr) {
         he = sge_copy_hostent(&re);
         SGE_ASSERT(he != nullptr);
      }
   }
#endif
#ifdef GETHOSTBYNAME_R5
#define SGE_GETHOSTBYNAME_FOUND

   /* This is for Solaris */
   DPRINTF (("Getting host by name - Solaris\n"));
   {
      char buffer[4096];
      struct hostent *help_he = nullptr;

      he = ocs::uti::c_alloc<hostent>();
      /* On Solaris, this function returns the pointer to my struct on success
       * and nullptr on failure. */
      help_he = gethostbyname_r(name, he, buffer, 4096, &l_errno);

      /* Since he contains pointers into buffer, and buffer goes away when we
       * exit this code block, we make a deep copy to return. */
      if (help_he != nullptr) {
         struct hostent *new_he = sge_copy_hostent(he);
         ocs::uti::c_free(he);
         he = new_he;
      } else {
         ocs::uti::c_free(he);
      }
   }
#endif
#ifdef GETHOSTBYNAME
#define SGE_GETHOSTBYNAME_FOUND

   /* Mac OS X >= 10.2 */
   DPRINTF (("Getting host by name - Thread safe\n"));
   he = gethostbyname(name);
   /* The location of the error code is actually undefined.  I'm just
    * assuming that it's in h_errno since that's where it is in the unsafe
    * version.
    * h_errno is, of course, not thread safe, but if there's an error we're
    * already screwed, so we won't worry too much about it.
    * An alternative would be to set errno to HOST_NOT_FOUND. */
   l_errno = h_errno;
   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent (he);
      /* do NOT free he, there was no malloc() */
      he = new_he;
   }
#endif
#ifdef GETHOSTBYNAME_M
#define SGE_GETHOSTBYNAME_FOUND
   DPRINTF (("Getting host by name - Mutex guarded\n"));

   ocs::uti::ScopedMutex guard("hostbyname", &hostbyname_mutex);

   he = gethostbyname(name);
   l_errno = h_errno;

   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent (he);
      /* do NOT free he, there was no malloc() */
      he = new_he;
   }
   guard.unlock();

#endif

#ifndef SGE_GETHOSTBYNAME_FOUND
#error "no sge_gethostbyname() definition for this architecture."
#endif

   time_t duration = time(nullptr) - now;
   gethostbyname_sec += duration;   /* profiling */

   /* warn about blocking gethostbyname() calls */
   if (duration > MAX_RESOLVER_BLOCKING) {
      WARNING("gethostbyname(%s) took %d seconds and returns %s\n", name, (int) duration, he ? "success" : (l_errno == HOST_NOT_FOUND) ? "HOST_NOT_FOUND" : (l_errno == TRY_AGAIN) ? "TRY_AGAIN" : (l_errno == NO_RECOVERY) ? "NO_RECOVERY" : (l_errno == NO_DATA) ? "NO_DATA" : (l_errno == NO_ADDRESS) ? "NO_ADDRESS" : "<unknown error>");
   }
   if (system_error_retval != nullptr) {
      *system_error_retval = l_errno;
   }

   DRETURN(he);
}

/**
 * @brief Make a deep copy of a struct hostent
 *
 * Makes a deep copy of a struct hostent so that sge_gethostbyname() can
 * free it's buffer for the gethostbyname_r() calls on Linux and Solaris.
 *
 * The addresses are copied with their length h_length, so a copy of an IPv6 result is complete (CS-3501).
 *
 * @param orig the hostent to copy
 * @return a deep copy of @p orig, to be released with #sge_free_hostent
 *
 * @note MT-NOTE: sge_copy_hostent() is MT safe
 */
struct hostent *sge_copy_hostent(struct hostent *orig) {
   DENTER(GDI_LAYER);

   struct hostent *copy = ocs::uti::c_alloc<hostent>();
   char **p = nullptr;
   int count = 0;

   /* Easy stuff first */
   copy->h_name = strdup(orig->h_name);
   copy->h_addrtype = orig->h_addrtype;
   copy->h_length = orig->h_length;

   /* Count the number of entries */
   count = 0;
   for (p = orig->h_addr_list; *p != nullptr; p++) {
      count++;
   }

   DPRINTF("%d names in h_addr_list\n", count);

   copy->h_addr_list = ocs::uti::c_alloc_uninit<char *>(count + 1);

   /* Copy the entries */
   count = 0;
   // CS-3501: an address was copied with the size of an IPv4 address while h_length kept the size given, so a
   // reader of an IPv6 copy read 16 bytes from a 4-byte buffer; the copy takes h_length bytes into a zeroed buffer
   // of at least the size of an IPv4 address
   const size_t addr_len = static_cast<size_t>(std::max(orig->h_length, 0));
   const size_t buffer_len = std::max(addr_len, sizeof(struct in_addr));
   for (p = orig->h_addr_list; *p != nullptr; p++) {
      copy->h_addr_list[count] = ocs::uti::c_alloc<char>(buffer_len);
      memcpy(copy->h_addr_list[count++], *p, addr_len);
   }

   copy->h_addr_list[count] = nullptr;

   /* Count the number of entries */
   count = 0;
   for (p = orig->h_aliases; *p != 0; p++) {
      count++;
   }

   DPRINTF("%d names in h_aliases\n", count);

   copy->h_aliases = ocs::uti::c_alloc_uninit<char *>(count + 1);

   /* Copy the entries */
   count = 0;
   for (p = orig->h_aliases; *p != 0; p++) {
      int tmp_size = (strlen(*p) + 1) * sizeof(char);

      copy->h_aliases[count] = ocs::uti::c_alloc_uninit<char>(tmp_size);
      memcpy(copy->h_aliases[count++], *p, tmp_size);
   }

   copy->h_aliases[count] = nullptr;
   DRETURN(copy);
}

/**
 * @brief Gethostbyaddr() wrapper
 *
 * Wrapps gethostbyaddr() function calls, measures time spent
 * in gethostbyaddr() and logs when very much time has passed.
 *
 * return value must be released by function caller (don't forget the
 * char** array lists inside of struct hostent)
 *
 * If possible (libcomm linked) use  HostResolve::cached_by_addr()
 * from libcomm. This will return an sge aliased hostname.
 *
 * @param addr the address to resolve
 * @param[out] system_error_retval receives the resolver error code; may be nullptr
 * @return the resolved host, or nullptr. Release it with #sge_free_hostent
 *
 * @note MT-NOTE: sge_gethostbyaddr() is MT safe
 *       MT-NOTE: sge_gethostbyaddr() uses a mutex to guard access to the
 *       MT-NOTE: gethostbyaddr() system call on all platforms other than Solaris,
 *       MT-NOTE: Linux.  Therefore, except on the aforementioned
 *       MT-NOTE: platforms, MT calls to gethostbyaddr() must go through
 *       MT-NOTE: sge_gethostbyaddr() to be MT safe.
 */
struct hostent *sge_gethostbyaddr(const struct in_addr *addr, int *system_error_retval) {
   DENTER(TOP_LAYER);

   struct hostent *he = nullptr;
   int l_errno;

   /* This method goes to great lengths to slip a reentrant gethostbyaddr into
    * the code without making changes to the rest of the source base.  That
    * basically means that we have to make some redundant copies to
    * return to the caller.  This method doesn't appear to be highly utilized,
    * so that's probably ok.  If it's not ok, the interface can be changed
    * later. */

   gethostbyaddr_calls++;      /* profiling */
   time_t now = time(nullptr);

#ifdef GETHOSTBYADDR_R8
#define SGE_GETHOSTBYADDR_FOUND
   /* This is for Linux */
   DPRINTF (("Getting host by addr - Linux\n"));
   {
      struct hostent re;
      char buffer[4096];

      /* No need to malloc he because it will end up pointing to re. */
      gethostbyaddr_r((const char *) addr, 4, AF_INET, &re, buffer, 4096, &he, &l_errno);

      /* Since re contains pointers into buffer, and both re and the buffer go
       * away when we exit this code block, we make a deep copy to return. */
      /* Yes, I do mean to check if he is nullptr and then copy re!  No, he
       * doesn't need to be freed first. */
      if (he != nullptr) {
         he = sge_copy_hostent(&re);
      }
   }
#endif
#ifdef GETHOSTBYADDR_R7
#define SGE_GETHOSTBYADDR_FOUND
   /* This is for Solaris */
   DPRINTF("Getting host by addr - Solaris\n");
   {
      char buffer[4096];
      struct hostent *help_he = nullptr;
      he = ocs::uti::c_alloc<hostent>();

      /* On Solaris, this function returns the pointer to my struct on success
       * and nullptr on failure. */
      help_he = gethostbyaddr_r((const char *)addr, 4, AF_INET, he, buffer, 4096, &l_errno);
      
      /* Since he contains pointers into buffer, and buffer goes away when we
       * exit this code block, we make a deep copy to return. */
      if (help_he != nullptr) {
         struct hostent *new_he = sge_copy_hostent(help_he);
         ocs::uti::c_free(he);
         he = new_he;
      } else {
         ocs::uti::c_free(he);
      }
   }
#endif

#ifdef GETHOSTBYADDR_M
#define SGE_GETHOSTBYADDR_FOUND
   /* This is for everone else. */
   DPRINTF (("Getting host by addr - Mutex guarded\n"));
   
   ocs::uti::ScopedMutex guard("hostbyaddr", &hostbyaddr_mutex);

   /* JG: TODO: shouldn't it always be sizeof(struct in_addr)? */
   he = gethostbyaddr((const char *)addr, 4, AF_INET);

   l_errno = h_errno;
   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent(he);
      /* do not free he, there was no malloc() */
      he = new_he;
   }
   guard.unlock();
#endif

#ifndef SGE_GETHOSTBYADDR_FOUND
#error "no sge_gethostbyaddr() definition for this architecture."
#endif
   time_t duration = time(nullptr) - now;
   gethostbyaddr_sec += duration;   /* profiling */

   /* warn about blocking gethostbyaddr() calls */
   if (duration > MAX_RESOLVER_BLOCKING) {
      WARNING("gethostbyaddr() took %d seconds and returns %s\n", (int) duration, he ? "success" : (l_errno == HOST_NOT_FOUND) ? "HOST_NOT_FOUND" : (l_errno == TRY_AGAIN) ? "TRY_AGAIN" : (l_errno == NO_RECOVERY) ? "NO_RECOVERY" : (l_errno == NO_DATA) ? "NO_DATA" : (l_errno == NO_ADDRESS) ? "NO_ADDRESS" : "<unknown error>");
   }
   if (system_error_retval != nullptr) {
      *system_error_retval = l_errno;
   }

   DRETURN(he);
}

/** @brief Release a hostent produced by this module
 *
 * @param[in,out] he_to_del address of the hostent to free; set to nullptr
 */
void sge_free_hostent(struct hostent **he_to_del) {
   struct hostent *he = nullptr;
   char **help = nullptr;

   /* nothing to free */
   if (he_to_del == nullptr) {
      return;
   }

   /* pointer points to nullptr, nothing to free */
   if (*he_to_del == nullptr) {
      return;
   }

   he = *he_to_del;

   /* free unique host name */
   ocs::uti::c_free(he->h_name);
   he->h_name = nullptr;

   /* free host aliases */
   if (he->h_aliases != nullptr) {
      help = he->h_aliases;
      while (*help != nullptr) {
         ocs::uti::c_free(*help);
         help++;
      }
      ocs::uti::c_free(he->h_aliases);
   }
   he->h_aliases = nullptr;

   /* free addr list */
   if (he->h_addr_list != nullptr) {
      help = he->h_addr_list;
      while (*help) {
         ocs::uti::c_free(*help);
         help++;
      }
      ocs::uti::c_free(he->h_addr_list);
   }
   he->h_addr_list = nullptr;

   /* free hostent struct */
   ocs::uti::c_free(*he_to_del);
}

namespace {
   /**
    * @brief Copy a host name up to a stop character, bounded, and terminate the copy
    * @tparam Upper whether each character is converted with toupper(), exactly as sge_strtoupper() converts it
    * @param dst the destination, with room for @p max_len + 1 characters
    * @param src the source, NUL-terminated
    * @param max_len the most characters copied
    * @param stop a character that ends the copy before it, or '\0' for none
    * @return the number of characters copied, the length of the copy
    */
   template <bool Upper>
   std::size_t host_copy(char *dst, const char *src, const std::size_t max_len, const char stop = '\0') {
      std::size_t i = 0;
      for (; i < max_len && src[i] != '\0' && src[i] != stop; ++i) {
         if constexpr (Upper) {
            dst[i] = static_cast<char>(toupper(src[i]));
         } else {
            dst[i] = src[i];
         }
      }
      dst[i] = '\0';
      return i;
   }

   /**
    * @brief The normalisation of sge_hostcpy(), optionally upper-cased while copying
    * @tparam Upper whether the copy is upper-cased, giving what sge_strtoupper() makes of the sge_hostcpy() result
    * @param dst the destination, with room for CL_MAXHOSTNAMELEN characters
    * @param raw the host name, not nullptr
    * @return the length of the copy, at most CL_MAXHOSTNAMELEN - 1
    */
   template <bool Upper>
   std::size_t hostcpy_impl(char *dst, const char *raw) {
      constexpr std::size_t N = CL_MAXHOSTNAMELEN;

      // A host group name and a matcher are not host names and are passed through
      // untouched. For the matcher this is what keeps two of them distinguishable:
      // the hash key of a host field is built from this function's result, so
      // truncating "gpu*.a.example.com" and "gpu*.b.example.com" at their first dot
      // would give both the same key, and looking one up would find the other.
      if (ocs::is_hgroup_name(raw) || ocs::is_matcher(raw)) {
         return host_copy<Upper>(dst, raw, N - 1);
      }

      const bool ignore_fqdn = ocs::Bootstrap::get_ignore_fqdn();
      const char *default_domain = ocs::Bootstrap::get_default_domain();
      const bool have_default_domain = default_domain && SGE_STRCASECMP(default_domain, NONE_STR) != 0;

      if (ignore_fqdn) {
         // only up to the first dot (or the full string if there is none), bounded
         return host_copy<Upper>(dst, raw, N - 1, '.');
      }

      if (have_default_domain && std::strchr(raw, '.') == nullptr) {
         // append ".<default_domain>" if there is room
         std::size_t len = host_copy<Upper>(dst, raw, N - 1);
         if (len + 1 < N) {
            dst[len++] = '.';
            len += host_copy<Upper>(dst + len, default_domain, N - len - 1);
         }
         return len;
      }

      // default: just copy
      return host_copy<Upper>(dst, raw, N - 1);
   }
} // namespace

/**
 * @brief Strcpy() for hostnames
 *
 * strcpy() for hostnames. Honours some configuration values:
 *    - Domain name may be ignored
 *    - Domain name may be replaced by a 'default domain'
 *    - Hostnames may be used as they are.
 *    - straight strcpy() for hostgroup names
 *
 * @param dst possibly modified hostname, with room for CL_MAXHOSTNAMELEN characters
 * @param raw hostname
 *
 * @see #sge_hostcmp, #sge_hostmatch, #ocs_hostcpy_upper
 */
void sge_hostcpy(char *dst, const char *raw) {
   if (!dst || !raw) {
      return;
   }
   hostcpy_impl<false>(dst, raw);
}

/**
 * @brief sge_hostcpy() and sge_strtoupper() in one pass, giving the length
 *
 * The result is byte for byte that of sge_hostcpy(dst, raw) followed by sge_strtoupper(dst, CL_MAXHOSTNAMELEN),
 * the normalised form a host field's hash key has; the characters are converted while they are copied, and the
 * length comes with them, so that the key needs no further pass.
 *
 * @param dst the destination, with room for CL_MAXHOSTNAMELEN characters
 * @param raw the host name
 * @return the length of the copy, at most CL_MAXHOSTNAMELEN - 1; 0 with @p dst untouched if an argument is nullptr
 *
 * @see #sge_hostcpy
 */
std::size_t ocs_hostcpy_upper(char *dst, const char *raw) {
   if (!dst || !raw) {
      return 0;
   }
   return hostcpy_impl<true>(dst, raw);
}

/**
 * @brief Strcmp() for hostnames
 *
 * strcmp() for hostnames. Honours some configuration values:
 *    - Domain name may be ignored
 *    - Domain name may be replaced by a 'default domain'
 *    - Hostnames may be used as they are.
 *
 * @param h1 1st hostname
 * @param h2 2nd hostname
 *
 * @return 0, 1 or -1
 *
 * @see #sge_hostmatch, #sge_hostcpy
 */
int sge_hostcmp(const char* h1, const char* h2) {
   DENTER(BASIS_LAYER);

   // Early exit if input is invalid
   if (h1 == nullptr || h2 == nullptr) {
      DRETURN(-1);
   }

   // Fast-path for equality
   if (h1 == h2) {
      DRETURN(0);
   }

   // Host group names and matchers are compared as they are, no normalization.
   // Routing them through sge_hostcpy() would give the same answer, since that
   // passes both through untouched, but this says the rule where a reader looks
   // for it and skips the scan for a domain part neither of them has.
   const bool h1_is_group = ocs::is_hgroup_name(h1) || ocs::is_matcher(h1);
   const bool h2_is_group = ocs::is_hgroup_name(h2) || ocs::is_matcher(h2);
   if (h1_is_group || h2_is_group) {
      DRETURN(SGE_STRCASECMP(h1, h2));
   }

   // Have the hostnames a domain suffix
   const bool h1_has_dot = (std::strchr(h1, '.') != nullptr);
   const bool h2_has_dot = (std::strchr(h2, '.') != nullptr);

   // Only matters if at least one has a domain suffix
   const bool ignore_fqdn = (h1_has_dot || h2_has_dot) ? ocs::Bootstrap::get_ignore_fqdn() : false;

   // Only matters if at least one name has no domain suffix
   const bool have_default_domain = (!h1_has_dot || !h2_has_dot) ? ocs::Bootstrap::has_default_domain() : false;

   // Determine if normalization is needed for either hostname
   const bool h1_needs_norm = (ignore_fqdn && h1_has_dot) || (have_default_domain && !h1_has_dot);
   const bool h2_needs_norm = (ignore_fqdn && h2_has_dot) || (have_default_domain && !h2_has_dot);
   if (!h1_needs_norm && !h2_needs_norm) {
      DRETURN(SGE_STRCASECMP(h1, h2));
   }

   // Normalize those strings were it is required and compare them
   const char* a = h1;
   const char* b = h2;
   char h1_cpy[CL_MAXHOSTNAMELEN + 1];
   char h2_cpy[CL_MAXHOSTNAMELEN + 1];
   if (h1_needs_norm) {
      sge_hostcpy(h1_cpy, h1);
      a = h1_cpy;
   }
   if (h2_needs_norm) {
      sge_hostcpy(h2_cpy, h2);
      b = h2_cpy;
   }
   DRETURN(SGE_STRCASECMP(a, b));
}

/**
 * @brief Fnmatch() for hostnames
 *
 * fnmatch() for hostnames. Honours some configuration values:
 *    - Domain name may be ignored
 *    - Domain name may be replaced by a 'default domain'
 *    - Hostnames may be used as they are.
 *
 * @param h1 1st hostname
 * @param h2 2nd hostname
 *
 * @return 0, 1 or -1
 *
 * @see #sge_hostcmp, #sge_hostcpy
 */
int sge_hostmatch(const char *h1, const char *h2) {
   DENTER(BASIS_LAYER);
   int cmp = -1;
   char h1_cpy[CL_MAXHOSTNAMELEN + 1], h2_cpy[CL_MAXHOSTNAMELEN + 1];

   if (h1 != nullptr && h2 != nullptr) {
      sge_hostcpy(h1_cpy, h1);
      sge_hostcpy(h2_cpy, h2);

      cmp = fnmatch(h1_cpy, h2_cpy, 0);

      DPRINTF("sge_hostmatch(%s, %s) = %d\n", h1_cpy, h2_cpy, cmp);
   }

   DRETURN(cmp);
}

/**
 * @brief Fnmatch() for a stored host name pattern against a host name
 *
 * Differs from #sge_hostmatch in the two points that matter for a pattern which
 * was brought into canonical form when it was written:
 *
 *   - **Only the host side is normalised.** The pattern is used exactly as it is
 *     stored. #sge_hostcpy finds the end of the domain-free part with a plain
 *     search for a dot, which is right for a name and wrong for a pattern: it
 *     knows nothing of bracket expressions and would cut `node[0.9]*` down to
 *     `node[0`. A pattern is normalised once, at the place where the result can
 *     be validated and reported, and never again afterwards.
 *   - **Both sides are lowered before comparing.** Host names compare
 *     case-insensitively everywhere in the system; fnmatch() on its own does not.
 *     Lowering both sides rather than passing a case-folding flag is what the
 *     evaluation of resource expressions does, so the two agree in the corners
 *     as well.
 *
 * @param pattern an fnmatch expression over host names, already in canonical form
 * @param host the host name to test, normalised here
 *
 * @return 0 if the host matches, non-zero if it does not, -1 on invalid input
 *
 * @see #sge_hostmatch, #sge_hostcpy
 */
int sge_hostmatch_pattern(const char *pattern, const char *host) {
   DENTER(BASIS_LAYER);

   if (pattern == nullptr || host == nullptr) {
      DRETURN(-1);
   }

   char pattern_cpy[CL_MAXHOSTNAMELEN + 1];
   char host_cpy[CL_MAXHOSTNAMELEN + 1];

   sge_strlcpy(pattern_cpy, pattern, sizeof(pattern_cpy));
   sge_strtolower(pattern_cpy, sizeof(pattern_cpy));

   sge_hostcpy(host_cpy, host);
   sge_strtolower(host_cpy, sizeof(host_cpy));

   const int cmp = fnmatch(pattern_cpy, host_cpy, 0);

   DPRINTF("sge_hostmatch_pattern(%s, %s) = %d\n", pattern_cpy, host_cpy, cmp);

   DRETURN(cmp);
}

/** @brief Is a host name format usable?
 *
 * Checks a format which an IPv4 address is taken out of a host name with,
 * and built back into one, e.g. "ip-%d-%d-%d-%d".
 *
 * A format has to hold exactly four "%d", one per octet: an address needs
 * every one of them, so any other number is refused rather than half
 * applied. A doubled percent stands for a literal one.
 *
 * No other conversion is accepted. The format reaches this code from a
 * bootstrap file and from an environment variable, and it is handed to
 * snprintf() to build a name. A conversion nobody accounted for would let
 * either of those decide what snprintf() reads.
 *
 * @param format the format to check
 * @return true if the format can be used
 *
 * @note MT-NOTE: sge_hostname_format_valid() is MT safe
 */
bool sge_hostname_format_valid(const char *format) {
   int count = 0;

   if (format == nullptr) {
      return false;
   }

   for (const char *pos = format; *pos != '\0'; pos++) {
      if (*pos != '%') {
         continue;
      }

      switch (*(pos + 1)) {
         case 'd':
            count++;
            pos++;
            break;
         case '%':
            pos++;
            break;
         default:
            return false;
      }
   }

   return count == 4;
}
