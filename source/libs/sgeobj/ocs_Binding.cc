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
 *   Portions of this code are Copyright 2011 Univa Inc.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Execution host topology values and the execd's core bookkeeping
 */

#include "uti/ocs_Topo.h"

#include "sgeobj/ocs_Binding.h"

#if defined(OCS_HWLOC)
/* 
 * these sockets cores or threads are currently in use from SGE 
 */
static char* logical_used_topology = nullptr;

static int logical_used_topology_length = 0;
#endif

/* arch independent functions */

/**
 * @brief Returns the amount of hw supported threads
 *
 * Retrieves the amount of hardware supported threads
 * the current execution host offers.
 *
 * @return The amount of threads the current host has.
 *
 * @note MT-NOTE: get_execd_amount_of_threads() is MT safe
 */
int get_execd_amount_of_threads() {
#if defined(OCS_HWLOC)
      return ocs::Topo::get_total_amount_of_threads();
#else   
      return 0;
#endif  
}

/**
 * @brief Returns the total amount of cores the host has
 *
 * Retrieves the total amount of cores the current host has.
 *
 * @return The amount of cores the current host has.
 *
 * @note MT-NOTE: get_execd_amount_of_cores() is MT safe
 */
int get_execd_amount_of_cores() {
#if defined(OCS_HWLOC)
      return ocs::Topo::get_total_amount_of_cores();
#else   
      return 0;
#endif
}

/**
 * @brief The total amount of sockets in the system
 *
 * Calculates the total amount of sockets available in the system.
 *
 * @return The total amount of sockets available in the system.
 *
 * @note MT-NOTE: get_execd_amount_of_sockets() is MT safe
 */
int get_execd_amount_of_sockets() {
#if defined(OCS_HWLOC)
   return ocs::Topo::get_total_amount_of_sockets();
#else
   return 0;
#endif
}

#if defined(OCS_HWLOC)

/**
 * @brief Fetch the topology string listing every core installed on this host
 *
 * @param[out] topology must point at a nullptr; receives a freshly allocated string
 * @param[out] length receives the length of that string
 * @return true when the topology could be read
 */
static bool get_execd_topology(char **topology, int *length) {
   bool success = false;

   /* topology must be a nullptr pointer */
   if (topology != nullptr && (*topology) == nullptr) {
      if (ocs::Topo::get_topology(topology, length)) {
         success = true;
      } else {
         success = false;
      }   
   }

  return success;
}

/**
 * @brief Free cores used by a job on module global accounting string
 *
 * Frees global resources (cores, sockets, or threads) which are marked as
 * being used (lower case letter, like 'c' 's' 't') in the given
 * topology string.
 *
 * @param topology Topology string with the occupied resources.
 * @param topology_length Length of the topology string
 *
 * @return true in case of success; false in case of a topology mismatch
 *
 * @note MT-NOTE: free_topology() is MT safe
 */
bool free_topology(const char *topology, const int topology_length) {
   /* free cores, sockets and threads in global accounting */
   int i;
   int size = topology_length;

   if (topology_length < 0) {
      /* size not known but we stop at \0 */
      size = 1000000;
   }
   
   for (i = 0; i < size && i < logical_used_topology_length && 
      topology[i] != '\0' && logical_used_topology[i] != '\0'; i++) {
      
      if (topology[i] == 'c') {
         if (logical_used_topology[i] != 'c' && logical_used_topology[i] != 'C') {
            /* topology type mismatch: input parameter is not like local topology */
            return false;
         } else {
            logical_used_topology[i] = 'C';
         }
      } else if (topology[i] == 't') {
         if (logical_used_topology[i] != 't' && logical_used_topology[i] != 'T') {
            /* topology type mismatch: input parameter is not like local topology */
            return false;
         } else {
            logical_used_topology[i] = 'T';
         }
      } else if (topology[i] == 's') {
         if (logical_used_topology[i] != 's' && logical_used_topology[i] != 'S') {
            /* topology type mismatch: input parameter is not like local topology */
            return false;
         } else {
            logical_used_topology[i] = 'S';
         }
      }

   }

   return true;
}

/**
 * @brief Read the host's topology once at execd startup
 *
 * Accounting marks cores in a copy of this string, so it has to exist before
 * the first job is started.
 *
 * @return true when the topology is available afterwards
 */
bool initialize_topology() {
   
   /* this is done when execution daemon starts        */
   
   if (logical_used_topology == nullptr) {
      if (get_execd_topology(&logical_used_topology, &logical_used_topology_length)) {
         return true;
      }
   }

   return false;
}

#endif
