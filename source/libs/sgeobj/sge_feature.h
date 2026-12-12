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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations for the product name and feature set
 *
 * @see sge_feature.cc
 */

#include <string>

#include "uti/sge_dstring.h"

/// Which form of the product name is wanted
typedef enum {
   FS_SHORT,         ///< the abbreviated name
   FS_LONG,          ///< the full name
   FS_VERSION,       ///< the version alone
   FS_SHORT_VERSION, ///< the abbreviated name with the version
   FS_LONG_VERSION   ///< the full name with the version
} featureset_product_name_id_t;

std::string &ocs_feature_product_name_append(std::string &out, featureset_product_name_id_t style);
std::string ocs_feature_product_name(featureset_product_name_id_t style);

// bridge for the callers that still write into a dstring (CS-3463)
const char *feature_get_product_name(featureset_product_name_id_t style, dstring *buffer);
