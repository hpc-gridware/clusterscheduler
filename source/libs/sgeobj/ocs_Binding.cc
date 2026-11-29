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
 * @brief Execution host topology values
 */

#include "uti/ocs_Topo.h"

#include "sgeobj/ocs_Binding.h"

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
