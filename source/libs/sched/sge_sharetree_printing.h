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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Rendering a share tree, for `qconf -sst` and friends
 *
 * The share tree of the fair share policy is a tree of users and projects
 * with configured shares and accumulated usage. This module renders it - as
 * plain text or as JSON - with the field selection and the delimiters the
 * caller asks for, which is how the same data feeds a human readable table
 * and a machine readable dump.
 */

#include "tom/ocs_Types.h"
#include "sgeobj/ocs_ShareTree.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "tom/ocs_List.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "rapidjson/writer.h"

/** @brief How a share tree dump is formatted */
struct format_t {
   bool name_format;         ///< Print the node names rather than only the values
   bool format_times;        ///< Render times as dates instead of as seconds
   const char *delim;        ///< Delimiter between two fields
   const char *line_delim;   ///< Delimiter between two lines
   const char *rec_delim;    ///< Delimiter between two records
   const char *str_format;   ///< Format used for string values
   const char *field_names;  ///< Comma separated fields to print, nullptr for all
   const char *line_prefix;  ///< String put in front of every line
};

namespace ocs {
   /** @brief The number of active array tasks per job owner and project (CS-3513)
    *
    * The key is the owner and the project of a job; an absent name (std::nullopt) is a job without one, which
    * is not the same as an empty name.
    */
   using ShareTreeActiveTasks = std::map<std::pair<std::optional<std::string>, std::optional<std::string>>,
                                         uint32_t>;

   /** @brief The objects a share tree report is computed from, copied out of a data store
    *
    * The report computes the job counts and the long and short term target shares of the nodes (CS-3513), adds
    * the users of the default nodes to the tree and computes proportions and, on request, the decayed usage in
    * the objects it reports from. These are copies, so that the computation and the rendering need no data
    * store lock and leave the data store untouched (CS-3515).
    */
   struct ShareTreeSnapshot {
      ocs::tom::ListPtr<ocs::tom::STN> sharetree; ///< The share tree, an empty handle when there is none
      ocs::tom::ListPtr<ocs::tom::UU> users;      ///< All users
      ocs::tom::ListPtr<ocs::tom::PR> projects;   ///< All projects
      ocs::tom::ListPtr<ocs::tom::US> usersets;   ///< All usersets, for the access lists of the projects
      ShareTreeActiveTasks active_tasks;          ///< The active array tasks of all jobs, per owner and project
      ocs::ShareTreeUsageConfig usage_config;     ///< halftime, compensation factor and usage weights
   };
}

ocs::ShareTreeSnapshot
ocs_sharetree_snapshot(ocs::tom::ConstList<ocs::tom::STN> sharetree, ocs::tom::ConstList<ocs::tom::UU> users,
                       ocs::tom::ConstList<ocs::tom::PR> projects, ocs::tom::ConstList<ocs::tom::US> usersets,
                       ocs::tom::ConstList<ocs::tom::JB> jobs);

std::string &
ocs_sharetree_print_hdr_append(std::string &out, const format_t *format);

std::string &
ocs_sharetree_print_append(std::string &out, ocs::ShareTreeSnapshot &snapshot, bool group_nodes, bool decay_usage,
                           const char **names, const format_t *format);

void
ocs_sharetree_print_json(rapidjson::StringBuffer &jsonBuffer, ocs::ShareTreeSnapshot &snapshot, bool group_nodes,
                         bool decay_usage, const char **names, const format_t *format);
