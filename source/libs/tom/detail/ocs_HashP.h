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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Internal handle of a hash table of a list
 */

#include <cstdint>

/// Handle of a hash table of a list; see @ref _tom_htable
struct _tom_htable;
using tom_htable = _tom_htable *;

/**
 * @brief Default list length below which no hash table is built
 *
 * A list shorter than this is searched linearly. A table that exists stays when
 * its list shrinks below it. Each thread can choose its own value with
 * ocs::tom::detail::hash_set_min_elems().
 * Provisional until fixed by measurement.
 */
constexpr uint32_t TOM_HASH_MIN_ELEMS = 16;

/**
 * @brief Default list length below which no hash table is built for a host field
 *
 * A host key is compared after normalising the stored name, so a linear search costs more than for other keys.
 * Measured with the qmaster_tom_perf check on 2026-11-23 (thresholds 16, 4 and 0, three runs each): 0 lowered the
 * scheduler CPU by 4.4 % against 16, with job lifecycle, queries and memory unchanged. Each thread can choose its own value with
 * ocs::tom::detail::hash_set_min_elems_host(), a process with the environment variable
 * `OCS_TOM_HASH_MIN_ELEMS_HOST`.
 */
constexpr uint32_t TOM_HASH_MIN_ELEMS_HOST = 0;
