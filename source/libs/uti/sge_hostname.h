#pragma once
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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Host name resolving, comparison and the host name cache
 */

#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstddef>

#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>

#include "comm/ocs_CommLimits.h"

/** @brief One entry of the host name cache
 *
 * Holds what the resolver returned for a host, together with the name the
 * administrator considers authoritative.
 */
struct host {
   struct hostent he;                 ///< copy of what `gethostbyname` returned
   char mainname[CL_MAXHOSTNAMELEN];  ///< the name the administrator regards as the main one
   int deleted;                       ///< set once the host can no longer be resolved
   struct host *alias;                ///< chain of aliases of this host
   struct host *next;                 ///< next entry in the cache
};

/* These external variables are used for profiling */
extern unsigned long gethostbyname_calls;   ///< number of `gethostbyname` calls made
extern unsigned long gethostbyname_sec;     ///< seconds spent in `gethostbyname`
extern unsigned long gethostbyaddr_calls;   ///< number of `gethostbyaddr` calls made
extern unsigned long gethostbyaddr_sec;     ///< seconds spent in `gethostbyaddr`

int sge_hostcmp(const char *h1, const char *h2);

int sge_hostmatch(const char *h1, const char *h2);

int sge_hostmatch_pattern(const char *pattern, const char *host);

void sge_hostcpy(char *dst, const char *raw);

std::size_t ocs_hostcpy_upper(char *dst, const char *raw);

/* resolver library wrappers */
struct hostent *sge_gethostbyname_retry(const char *name);

struct hostent *sge_gethostbyname(const char *name, int *system_error_retval);

struct hostent *sge_gethostbyaddr(const struct in_addr *addr, int *system_error_retval);

void sge_free_hostent(struct hostent **he);

struct hostent *sge_copy_hostent(struct hostent *orig);

bool sge_hostname_format_valid(const char *format);


int sge_get_qmaster_port(bool *from_services);

int sge_get_execd_port();
