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
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"

#define SGE_MAXNISRETRY 5

#ifndef h_errno
extern int h_errno;
#endif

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

/****** sge_hostname/sge_get_qmaster_port() ************************************
*  NAME
*     sge_get_qmaster_port() -- get qmaster port
*
*  SYNOPSIS
*     int sge_get_qmaster_port(bool *from_services) 
*
*  FUNCTION
*     This function returns the TCP/IP port of the qmaster daemon. It returns
*     a cached value from a previous run. The cached value will be refreshed
*     every 10 Minutes. The port may come from environment variable
*     SGE_QMASTER_PORT or the services files entry "sge_qmaster".
*
*  INPUTS
*     bool *from_services - Pointer to a boolean which is set to true
*                           when the port value comes from the services file.
*
*  RESULT
*     int - port of qmaster
*
*******************************************************************************/
#define SGE_PORT_CACHE_TIMEOUT 60*10   /* 10 Min. */

int sge_get_qmaster_port(bool *from_services) {
   char *port = nullptr;
   int int_port = -1;

   struct timeval now;
   static long next_timeout = 0;
   static int cached_port = -1;
   static bool is_port_from_services_file = false;

   DENTER(GDI_LAYER);

   sge_mutex_lock("get_qmaster_port_mutex", __func__, __LINE__, &get_qmaster_port_mutex);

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
      sge_mutex_unlock("get_qmaster_port_mutex", __func__, __LINE__, &get_qmaster_port_mutex);
      DRETURN(int_port);
   }

   /* get port from environment variable SGE_QMASTER_PORT */
   port = getenv("SGE_QMASTER_PORT");
   if (port != nullptr) {
      int_port = atoi(port);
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
         sge_mutex_unlock("get_qmaster_port_mutex", __func__, __LINE__, &get_qmaster_port_mutex);
         sge_exit(1);
      }
   } else {
      /* set new timeout time */
      gettimeofday(&now, nullptr);
      next_timeout = now.tv_sec + SGE_PORT_CACHE_TIMEOUT;

      /* set new port value */
      cached_port = int_port;
   }

   sge_mutex_unlock("get_qmaster_port_mutex", __func__, __LINE__, &get_qmaster_port_mutex);

   DRETURN(int_port);
}

int sge_get_execd_port() {
   char *port = nullptr;
   int int_port = -1;

   struct timeval now;
   static long next_timeout = 0;
   static int cached_port = -1;

   DENTER(TOP_LAYER);

   sge_mutex_lock("get_execd_port_mutex", __func__, __LINE__, &get_execd_port_mutex);

   /* check for reresolve timeout */
   gettimeofday(&now, nullptr);

   if (next_timeout > 0) {
      DPRINTF("reresolve port timeout in %ld\n", next_timeout - now.tv_sec);
   }
   if (cached_port >= 0 && next_timeout > now.tv_sec) {
      int_port = cached_port;
      DPRINTF("returning cached port value: %d\n", int_port);
      sge_mutex_unlock("get_execd_port_mutex", __func__, __LINE__, &get_execd_port_mutex);
      return int_port;
   }

   port = getenv("SGE_EXECD_PORT");
   if (port != nullptr) {
      int_port = atoi(port);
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
         sge_mutex_unlock("get_execd_port_mutex", __func__, __LINE__, &get_execd_port_mutex);
         sge_exit(1);
      }
   } else {
      /* set new timeout time */
      gettimeofday(&now, nullptr);
      next_timeout = now.tv_sec + SGE_PORT_CACHE_TIMEOUT;

      /* set new port value */
      cached_port = int_port;
   }

   sge_mutex_unlock("get_execd_port_mutex", __func__, __LINE__, &get_execd_port_mutex);

   DRETURN(int_port);

}

/* this globals are used for profiling */
unsigned long gethostbyname_calls = 0;
unsigned long gethostbyname_sec = 0;
unsigned long gethostbyaddr_calls = 0;
unsigned long gethostbyaddr_sec = 0;


#ifdef GETHOSTBYNAME_M
/* guards access to the non-MT-safe gethostbyname system call */
static pthread_mutex_t hostbyname_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

#ifdef GETHOSTBYADDR_M
/* guards access to the non-MT-safe gethostbyaddr system call */
static pthread_mutex_t hostbyaddr_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

#define MAX_RESOLVER_BLOCKING 15

/****** uti/hostname/sge_gethostbyname_retry() *************************************
*  NAME
*     sge_gethostbyname_retry() -- gethostbyname() wrapper
*
*  SYNOPSIS
*     struct hostent *sge_gethostbyname_retry(const char *name)
*
*  FUNCTION
*     Wraps sge_gethostbyname() function calls, and retries if the host is not
*     found.
*
*     return value must be released by function caller (don't forget the 
*     char** array lists inside of struct hostent)
*
*     If possible (libcomm linked) use getuniquehostname() or 
*     cl_com_cached_gethostbyname() or cl_com_gethostname() from commlib.
*
*     This will return an sge aliased hostname.
*
*  NOTES
*     MT-NOTE: see sge_gethostbyname()
*******************************************************************************/
struct hostent *sge_gethostbyname_retry(
        const char *name
) {
   int i;
   struct hostent *he;

   DENTER(TOP_LAYER);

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

/****** uti/host/sge_gethostbyname() ****************************************
*  NAME
*     sge_gethostbyname() -- gethostbyname() wrapper
*
*  SYNOPSIS
*     struct hostent *sge_gethostbyname(const char *name)
*
*  FUNCTION
*     Wrapps gethostbyname() function calls, measures time spent 
*     in gethostbyname() and logs when very much time has passed.
*
*     return value must be released by function caller (don't forget the 
*     char* array lists inside of struct hostent)
*
*     If possible (libcomm linked) use getuniquehostname() or 
*     cl_com_cached_gethostbyname() or cl_com_gethostname() from libcomm.
*
*     This will return an sge aliased hostname.
*
*
*  NOTES
*     MT-NOTE: sge_gethostbyname() is MT safe
*     MT-NOTE: sge_gethostbyname() uses a mutex to guard access to the
*     MT-NOTE: gethostbyname() system call on all platforms other than Solaris,
*     MT-NOTE: Linux and MacOS 10.2 and greater.  Therefore,
*     MT-NOTE: except on the aforementioned platforms, MT calls to
*     MT-NOTE: gethostbyname() must go through sge_gethostbyname() to be MT safe.
*******************************************************************************/
struct hostent *sge_gethostbyname(const char *name, int *system_error_retval) {
   struct hostent *he = nullptr;
   int l_errno = 0;

   DENTER(GDI_LAYER);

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

      he = (struct hostent *)sge_malloc (sizeof (struct hostent));
      SGE_ASSERT(he != nullptr);
      memset(he, 0, sizeof(struct hostent));
      /* On Solaris, this function returns the pointer to my struct on success
       * and nullptr on failure. */
      help_he = gethostbyname_r(name, he, buffer, 4096, &l_errno);

      /* Since he contains pointers into buffer, and buffer goes away when we
       * exit this code block, we make a deep copy to return. */
      if (help_he != nullptr) {
         struct hostent *new_he = sge_copy_hostent(he);
         sge_free(&he);
         he = new_he;
      } else {
         sge_free(&he);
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

   sge_mutex_lock("hostbyname", __func__, __LINE__, &hostbyname_mutex);

   he = gethostbyname(name);
   l_errno = h_errno;

   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent (he);
      /* do NOT free he, there was no malloc() */
      he = new_he;
   }
   sge_mutex_unlock("hostbyname", __func__, __LINE__, &hostbyname_mutex);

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
 * Makes a deep copy of a struct hostent so that sge_gethostbyname() can free its buffer for the gethostbyname_r()
 * calls on Linux and Solaris. The addresses are copied with their length h_length, so a copy of an IPv6 result is
 * complete (CS-3501).
 *
 * @param orig the hostent to copy
 * @return a deep copy of @p orig, to be released with sge_free_hostent()
 *
 * @note MT-NOTE: sge_copy_hostent() is MT safe
 */
struct hostent *sge_copy_hostent(struct hostent *orig) {
   struct hostent *copy = (struct hostent *) sge_malloc(sizeof(struct hostent));
   char **p = nullptr;
   int count = 0;

   DENTER(GDI_LAYER);

   if (copy != nullptr) {
      /* reset the malloced memory */
      memset(copy, 0, sizeof(struct hostent));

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

      copy->h_addr_list = (char **) sge_malloc(sizeof(char *) * (count + 1));

      /* Copy the entries */
      count = 0;
      // CS-3501: an address was copied with the size of an IPv4 address while h_length kept the size given, so a
      // reader of an IPv6 copy read 16 bytes from a 4-byte buffer; the copy takes h_length bytes into a zeroed
      // buffer of at least the size of an IPv4 address
      const size_t addr_len = static_cast<size_t>(std::max(orig->h_length, 0));
      const size_t buffer_len = std::max(addr_len, sizeof(struct in_addr));
      for (p = orig->h_addr_list; *p != nullptr; p++) {
         copy->h_addr_list[count] = sge_malloc(buffer_len);
         memset(copy->h_addr_list[count], 0, buffer_len);
         memcpy(copy->h_addr_list[count++], *p, addr_len);
      }

      copy->h_addr_list[count] = nullptr;

      /* Count the number of entries */
      count = 0;
      for (p = orig->h_aliases; *p != 0; p++) {
         count++;
      }

      DPRINTF("%d names in h_aliases\n", count);

      copy->h_aliases = (char **) sge_malloc(sizeof(char *) * (count + 1));

      /* Copy the entries */
      count = 0;
      for (p = orig->h_aliases; *p != 0; p++) {
         int tmp_size = (strlen(*p) + 1) * sizeof(char);

         copy->h_aliases[count] = sge_malloc(tmp_size);
         memcpy(copy->h_aliases[count++], *p, tmp_size);
      }

      copy->h_aliases[count] = nullptr;
   }
   DRETURN(copy);
}

/****** uti/host/sge_gethostbyaddr() ****************************************
*  NAME
*     sge_gethostbyaddr() -- gethostbyaddr() wrapper
*
*  SYNOPSIS
*     struct hostent *sge_gethostbyaddr(const struct in_addr *addr)
*
*  FUNCTION
*     Wrapps gethostbyaddr() function calls, measures time spent 
*     in gethostbyaddr() and logs when very much time has passed.
*
*     return value must be released by function caller (don't forget the 
*     char** array lists inside of struct hostent)
*
*     If possible (libcomm linked) use  cl_com_cached_gethostbyaddr() 
*     from libcomm. This will return an sge aliased hostname.
*
*
*  NOTES
*     MT-NOTE: sge_gethostbyaddr() is MT safe
*     MT-NOTE: sge_gethostbyaddr() uses a mutex to guard access to the
*     MT-NOTE: gethostbyaddr() system call on all platforms other than Solaris,
*     MT-NOTE: Linux.  Therefore, except on the aforementioned
*     MT-NOTE: platforms, MT calls to gethostbyaddr() must go through
*     MT-NOTE: sge_gethostbyaddr() to be MT safe.
*******************************************************************************/
struct hostent *sge_gethostbyaddr(const struct in_addr *addr, int *system_error_retval) {
   struct hostent *he = nullptr;
   int l_errno;

   DENTER(TOP_LAYER);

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
      he = (struct hostent *)sge_malloc(sizeof(struct hostent));
      if (he != nullptr) {
         memset(he, 0, sizeof(struct hostent));

         /* On Solaris, this function returns the pointer to my struct on success
          * and nullptr on failure. */
         help_he = gethostbyaddr_r((const char *)addr, 4, AF_INET, he, buffer, 4096, &l_errno);
      
         /* Since he contains pointers into buffer, and buffer goes away when we
          * exit this code block, we make a deep copy to return. */
         if (help_he != nullptr) {
            struct hostent *new_he = sge_copy_hostent(help_he);
            sge_free(&he);
            he = new_he;
         } else {
            sge_free(&he);
         }
      }
   }
#endif

#ifdef GETHOSTBYADDR
#define SGE_GETHOSTBYADDR_FOUND
   /* This is for HPUX >= 11 */
   DPRINTF("Getting host by addr - Thread safe\n");
   he = gethostbyaddr((const char *)addr, 4, AF_INET);
   /*
    * JG: TODO: shouldn't it be 
    * he = gethostbyaddr((const char *)addr, sizeof(struct in_addr), AF_INET);
    */

   /* The location of the error code is actually undefined.  I'm just
    * assuming that it's in h_errno since that's where it is in the unsafe
    * version.
    * h_errno is, of course, not thread safe, but if there's an error we're
    * already screwed, so we won't worry too much about it.
    * An alternative would be to set errno to HOST_NOT_FOUND. */
   l_errno = h_errno;
   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent(he);
      /* do not free he, there was no malloc() */
      he = new_he;
   }
#endif


#ifdef GETHOSTBYADDR_M
#define SGE_GETHOSTBYADDR_FOUND
   /* This is for everone else. */
   DPRINTF (("Getting host by addr - Mutex guarded\n"));
   
   sge_mutex_lock("hostbyaddr", __func__, __LINE__, &hostbyaddr_mutex);

   /* JG: TODO: shouldn't it always be sizeof(struct in_addr)? */
   he = gethostbyaddr((const char *)addr, 4, AF_INET);

   l_errno = h_errno;
   if (he != nullptr) {
      struct hostent *new_he = sge_copy_hostent(he);
      /* do not free he, there was no malloc() */
      he = new_he;
   }
   sge_mutex_unlock("hostbyaddr", __func__, __LINE__, &hostbyaddr_mutex);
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
   sge_free(&(he->h_name));
   he->h_name = nullptr;

   /* free host aliases */
   if (he->h_aliases != nullptr) {
      help = he->h_aliases;
      while (*help != nullptr) {
         sge_free(help);
         help++;
      }
      sge_free(&(he->h_aliases));
   }
   he->h_aliases = nullptr;

   /* free addr list */
   if (he->h_addr_list != nullptr) {
      help = he->h_addr_list;
      while (*help) {
         sge_free(help);
         help++;
      }
      sge_free(&(he->h_addr_list));
   }
   he->h_addr_list = nullptr;

   /* free hostent struct */
   sge_free(he_to_del);
}

/****** uti/hostname/sge_hostcpy() ********************************************
*  NAME
*     sge_hostcpy() -- strcpy() for hostnames.
*
*  SYNOPSIS
*     void sge_hostcpy(char *dst, const char *raw)
*
*  FUNCTION
*     strcpy() for hostnames. Honours some configuration values:
*        - Domain name may be ignored
*        - Domain name may be replaced by a 'default domain'
*        - Hostnames may be used as they are.
*        - straight strcpy() for hostgroup names
*
*  INPUTS
*     char *dst       - possibly modified hostname
*     const char *raw - hostname
*
*  SEE ALSO
*     uti/hostname/sge_hostcmp()
*     uti/hostname/sge_hostmatch()
*
*  NOTES:
*     MT-NOTE: sge_hostcpy() is MT safe
******************************************************************************/
void sge_hostcpy(char *dst, const char *raw) {
   if (!dst || !raw) {
      return;
   }

   constexpr size_t N = CL_MAXHOSTNAMELEN;

   if (ocs::is_hgroup_name(raw)) {
      sge_strlcpy(dst, raw, N);
      return;
   }

   const bool ignore_fqdn = ocs::Bootstrap::get_ignore_fqdn();
   const char* default_domain = ocs::Bootstrap::get_default_domain();
   const bool have_default_domain = default_domain && SGE_STRCASECMP(default_domain, NONE_STR) != 0;

   // Find first '.' once (raw scan only once)
   const char* dot = std::strchr(raw, '.');

   if (ignore_fqdn) {
      // copy only up to dot (or full string if no dot), bounded
      size_t len = dot ? static_cast<size_t>(dot - raw) : std::strlen(raw);
      if (len >= N) {
         len = N - 1;
      }
      std::memcpy(dst, raw, len);
      dst[len] = '\0';
      return;
   }

   if (have_default_domain && !dot) {
      // Append ".<default_domain>" without snprintf
      size_t raw_len = std::strlen(raw);
      if (raw_len >= N) {
         raw_len = N - 1;
      }
      std::memcpy(dst, raw, raw_len);
      dst[raw_len] = '\0';

      // add '.' + domain if there is room
      if (raw_len + 1 < N) {
         dst[raw_len] = '.';
         dst[raw_len + 1] = '\0';
         sge_strlcpy(dst + raw_len + 1, default_domain, N - (raw_len + 1));
      }
      return;
   }

   // Default: just copy
   sge_strlcpy(dst, raw, N);
}

/****** uti/hostname/sge_hostcmp() ********************************************
*  NAME
*     sge_hostcmp() -- strcmp() for hostnames
*
*  SYNOPSIS
*     int sge_hostcmp(const char *h1, const char*h2)
*
*  FUNCTION
*     strcmp() for hostnames. Honours some configuration values:
*        - Domain name may be ignored
*        - Domain name may be replaced by a 'default domain'
*        - Hostnames may be used as they are.
*
*  INPUTS
*     const char *h1 - 1st hostname
*     const char *h2 - 2nd hostname
*
*  RESULT
*     int - 0, 1 or -1
*
*  SEE ALSO
*     uti/hostname/sge_hostmatch()
*     uti/hostname/sge_hostcpy()
*
*  NOTES:
*     MT-NOTE: sge_hostcmp() is MT safe
******************************************************************************/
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

   // Host group names are compared as they are, no normalization
   const bool h1_is_group = ocs::is_hgroup_name(h1);
   const bool h2_is_group = ocs::is_hgroup_name(h2);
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

/****** uti/hostname/sge_hostmatch() ********************************************
*  NAME
*     sge_hostmatch() -- fnmatch() for hostnames
*
*  SYNOPSIS
*     int sge_hostmatch(const char *h1, const char*h2)
*
*  FUNCTION
*     fnmatch() for hostnames. Honours some configuration values:
*        - Domain name may be ignored
*        - Domain name may be replaced by a 'default domain'
*        - Hostnames may be used as they are.
*
*  INPUTS
*     const char *h1 - 1st hostname
*     const char *h2 - 2nd hostname
*
*  RESULT
*     int - 0, 1 or -1
*
*  SEE ALSO
*     uti/hostname/sge_hostcmp()
*     uti/hostname/sge_hostcpy()
*
*  NOTES:
*     MT-NOTE: sge_hostmatch() is MT safe
******************************************************************************/
int sge_hostmatch(const char *h1, const char *h2) {
   DENTER(BASIS_LAYER);
   int cmp = -1;
   char h1_cpy[CL_MAXHOSTNAMELEN + 1], h2_cpy[CL_MAXHOSTNAMELEN + 1];

   if (h1 != nullptr && h2 != nullptr) {
      sge_hostcpy(h1_cpy, h1);
      sge_hostcpy(h2_cpy, h2);

      cmp = fnmatch(h1_cpy, h2_cpy, 0);

      DPRINTF("sge_hostmatch(%s, %s) = %d\n", h1_cpy, h2_cpy);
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

/****** uti/host/sge_hostname_format_valid() **********************************
*  NAME
*     sge_hostname_format_valid() -- is a host name format usable?
*
*  SYNOPSIS
*     bool sge_hostname_format_valid(const char *format)
*
*  FUNCTION
*     Checks a format which an IPv4 address is taken out of a host name with,
*     and built back into one, e.g. "ip-%d-%d-%d-%d".
*
*     A format has to hold exactly four "%d", one per octet: an address needs
*     every one of them, so any other number is refused rather than half
*     applied. A doubled percent stands for a literal one.
*
*     No other conversion is accepted. The format reaches this code from a
*     bootstrap file and from an environment variable, and it is handed to
*     snprintf() to build a name. A conversion nobody accounted for would let
*     either of those decide what snprintf() reads.
*
*  INPUTS
*     const char *format - the format to check
*
*  RESULT
*     bool - true if the format can be used
*
*  NOTES
*     MT-NOTE: sge_hostname_format_valid() is MT safe
******************************************************************************/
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
