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
 * @brief The product name in the forms the clients print it
 *
 * @see sge_feature.h
 */

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_Version.h"

#include "sgeobj/sge_feature.h"

#include "ocs_build_id.h"

/**
 * @brief Append the product name
 *
 * The text depends on the style parameter. An invalid style value is interpreted as FS_SHORT. A build id, if the
 * build was given one, is appended in parentheses (see ocs_build_id.h).
 *
 * @param out the string to append to; its content is kept
 * @param style FS_SHORT = short name, FS_LONG = long name, FS_VERSION = version, FS_SHORT_VERSION = short name
 *              and version, FS_LONG_VERSION = long name and version
 * @return @p out
 *
 * @note MT-NOTE: ocs_feature_product_name_append() is MT safe
 */
std::string &
ocs_feature_product_name_append(std::string &out, const featureset_product_name_id_t style) {
   DENTER(TOP_LAYER);

   switch (style) {
      case FS_LONG:
         out.append(ocs::Version::get_long_product_name());
         break;

      case FS_VERSION:
         out.append(ocs::Version::get_version_string());
         break;

      // name and version were printed with SFN, i.e. cut at 100 characters, which neither reaches
      case FS_SHORT_VERSION:
         out.append(ocs::Version::get_short_product_name(), 0, 100);
         out.push_back(' ');
         out.append(ocs::Version::get_version_string(), 0, 100);
         break;

      case FS_LONG_VERSION:
         out.append(ocs::Version::get_long_product_name(), 0, 100);
         out.push_back(' ');
         out.append(ocs::Version::get_version_string(), 0, 100);
         break;

      case FS_SHORT:
      default:
         out.append(ocs::Version::get_short_product_name());
         break;
   }
   if constexpr (sizeof(CMAKE_BUILD_ID) > 1) {
      out.append(" (");
      out.append(CMAKE_BUILD_ID);
      out.push_back(')');
   }

   DRETURN(out);
}

/**
 * @brief The product name
 *
 * A thin wrapper of ocs_feature_product_name_append(); never keep a c_str() of the result.
 *
 * @param style see ocs_feature_product_name_append()
 * @return the product name
 *
 * @note MT-NOTE: ocs_feature_product_name() is MT safe
 */
std::string
ocs_feature_product_name(const featureset_product_name_id_t style) {
   std::string out;
   ocs_feature_product_name_append(out, style);
   return out;
}

/**
 * @brief Write the product name into a dstring, a bridge over ocs_feature_product_name_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param style see ocs_feature_product_name_append()
 * @param buffer receives the product name, overwritten
 * @return the text of @p buffer
 *
 * @note MT-NOTE: feature_get_product_name() is MT safe
 */
const char *feature_get_product_name(const featureset_product_name_id_t style, dstring *buffer) {
   std::string text;
   return sge_dstring_copy_string(buffer, ocs_feature_product_name_append(text, style).c_str());
}
