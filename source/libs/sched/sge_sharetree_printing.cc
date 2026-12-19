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
 * @brief Rendering a share tree, for `qconf -sst` and friends
 *
 * The share tree of the fair share policy is a tree of users and projects
 * with configured shares and accumulated usage. This module renders it - as
 * plain text or as JSON - with the field selection and the delimiters the
 * caller asks for, which is how the same data feeds a human readable table
 * and a machine readable dump.
 */

#include <cstring>
#include <string>
#include <vector>
#include <pthread.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_ShareTree.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/sge_usage.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Select.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/tom/ocs_tom_UPP.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "sge_sharetree_printing.h"

/** @brief Type of one printable field of a share tree node */
typedef enum {
   ULONG_T=0,   ///< Unsigned integer
   DATE_T,      ///< Time value, printed as a date when `format_times` is set
   STRING_T,    ///< String
   DOUBLE_T     ///< Floating point value
} item_type_t;

/** @brief One printable field of a share tree node */
struct item_t {
   const char *name;   ///< Field name, as it appears in the header and in `field_names`
   item_type_t type;   ///< How to render `val`
   void *val;          ///< Pointer to the value, interpreted according to `type`
};


/* This module uses a number of module global variables.
 * Access to these variables will be locked using this mutex.
 */
static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;

static double mem, cpu, io, ltmem, ltcpu, ltio, level, total,
       lt_share, st_share, actual_share, combined_usage;
static uint64_t current_time, time_stamp;
static uint32_t shares, job_count;
static const char *node_name, *user_name, *project_name;

static const item_t item[] = {
    { "curr_time", DATE_T, &current_time },
    { "usage_time", DATE_T, &time_stamp },
    { "node_name", STRING_T, &node_name },
    { "user_name", STRING_T, &user_name },
    { "project_name", STRING_T, &project_name },
    { "shares", ULONG_T, &shares },
    { "job_count", ULONG_T, &job_count },
    { "level%", DOUBLE_T, &level },
    { "total%", DOUBLE_T, &total },
    { "long_target_share", DOUBLE_T, &lt_share },
    { "short_target_share", DOUBLE_T, &st_share },
    { "actual_share", DOUBLE_T, &actual_share },
    { "usage", DOUBLE_T, &combined_usage },
    { "cpu", DOUBLE_T, &cpu },
    { "mem", DOUBLE_T, &mem },
    { "io", DOUBLE_T, &io },
    { "ltcpu", DOUBLE_T, &ltcpu },
    { "ltmem", DOUBLE_T, &ltmem },
    { "ltio", DOUBLE_T, &ltio }
};

static const int items = sizeof(item) / sizeof(item_t);

/* ------------- static functions ---------------- */

/**
 * @brief Set the proportion of the shares of a node and its subtree
 * @param node the node
 * @param parent_percent the adjusted proportion of the parent node
 * @param sibling_shares the sum of the shares of the node and its siblings
 */
static void
calculate_share_percents(const ocs::tom::Element<ocs::tom::STN> node, const double parent_percent,
                         const double sibling_shares) {
   DENTER(TOP_LAYER);
   double sum_shares=0;

   for (auto child : node.get<STN_children>()) {
      sum_shares += child.get<STN_shares>();
   }

   if (sibling_shares > 0) {
      node.set<STN_proportion>(
		 (double)node.get<STN_shares>() / (double)sibling_shares);
   } else {
      node.set<STN_proportion>(0);
   }

   if (sibling_shares > 0) {
      node.set<STN_adjusted_proportion>(
		 parent_percent *
		 (double)node.get<STN_shares>() / (double)sibling_shares);
   } else {
      node.set<STN_adjusted_proportion>(0);
   }

   for (auto child : node.get<STN_children>()) {
      calculate_share_percents(child, node.get<STN_adjusted_proportion>(), sum_shares);
   }
   DRETURN_VOID;
}

/**
 * @brief The value of one usage entry
 * @param usage the usage
 * @param name the name of the entry
 * @return the value, 0 if @p usage has no such entry
 */
static double
get_usage_value(const ocs::tom::ConstList<ocs::tom::UA> usage, const char *name) {
   DENTER(TOP_LAYER);
   double value = 0;

   auto ue = usage.find_first<UA_name>(name);
   if (ue) {
      value = ue.get<UA_value>();
   }

   DRETURN(value);
}

/**
 * @brief Print one field of a sharetree node
 *
 * Appends the field to the text form and/or writes it as key and value to the JSON writer. A non-zero
 * DATE_T value is printed as formatted time if @p format requests it, otherwise as plain number.
 *
 * @param out    the text form is appended here, or nullptr
 * @param writer the JSON form is written here, or nullptr
 * @param field  the field to print
 * @param format the output format
 * @return nothing
 */
static void
print_field(std::string *out, rapidjson::Writer<rapidjson::StringBuffer> *writer, const item_t *field,
            const format_t *format) {
   // print item name (key in case of json)
   if (out != nullptr && format->name_format) {
      ocs::uti::sprintf_append(*out, "%s=", field->name);
   }
   if (writer != nullptr) {
      writer->Key(field->name);
   }

   // print item data
   switch (field->type) {
      case ULONG_T:
         if (out != nullptr) {
            ocs::uti::append_number(*out, *static_cast<uint32_t *>(field->val));
         }
         if (writer != nullptr) {
            writer->Uint64(*(uint32_t *) field->val);
         }
         break;
      case DATE_T: {
         uint64_t t = *(uint64_t *) field->val;
         if (out != nullptr) {
            if (t && format->format_times) {
               ocs::uti::sprintf_append(*out, format->str_format, ocs_ctime64(t).c_str());
            } else {
               ocs::uti::append_number(*out, t);
            }
         }
         if (writer != nullptr) {
            writer->Uint64(t);
         }
      }
         break;
      case DOUBLE_T:
         if (out != nullptr) {
            ocs::uti::sprintf_append(*out, "%f", *(double *) field->val);
         }
         if (writer != nullptr) {
            writer->Double(*(double *) field->val);
         }
         break;
      case STRING_T:
         if (out != nullptr) {
            ocs::uti::sprintf_append(*out, format->str_format, *(char **) field->val);
         }
         if (writer != nullptr) {
            writer->String(*(char **) field->val);
         }
         break;
   }

   if (out != nullptr) {
      // through the format, so that a missing delimiter is written as "(null)" as before
      ocs::uti::sprintf_append(*out, "%s", format->delim);
   }
}

/**
 * @brief Print one node
 * @param out the text form is appended here, or nullptr
 * @param jsonBuffer the JSON form is appended here, or nullptr
 * @param node the node
 * @param user the user the node stands for, or an empty handle
 * @param project the project the node or one of its parents stands for, or an empty handle
 * @param names the full names of the nodes to print, nullptr terminated; nullptr prints every node
 * @param format the format
 * @param parent the parent node, an empty handle for the root node
 * @param parent_node_names the full name of the parent node
 */
static void
print_node(std::string *out, rapidjson::StringBuffer *jsonBuffer, const ocs::tom::ConstElement<ocs::tom::STN> node,
           const ocs::tom::ConstElement<ocs::tom::UU> user, const ocs::tom::ConstElement<ocs::tom::PR> project,
           const char **names, const format_t *format, const ocs::tom::ConstElement<ocs::tom::STN> parent,
           const char *parent_node_names) {
   DENTER(TOP_LAYER);
   if (node) {
      ocs::tom::ConstList<ocs::tom::UA> usage;
      ocs::tom::ConstList<ocs::tom::UA> ltusage;
      int i, fields_printed=0;
      // node_name, which the item table reads, points into this string until the node is printed
      std::string node_name_buffer;
      rapidjson::Writer<rapidjson::StringBuffer> *writer = nullptr;
      if (jsonBuffer != nullptr) {
         // we write multiple lines into the buffer, start a new line
         // the current stable version of rapidjson (1.1.0) doesn't have GetLength().
         // GetSize() gives us the size in characters (not bytes) which is OK as well here
         if (jsonBuffer->GetSize() > 0) {
            jsonBuffer->Put('\n');
         }
         writer = new rapidjson::Writer<rapidjson::StringBuffer>(*jsonBuffer);
      }

      current_time = sge_get_gmt64();
      /* CS-1239: previously this only read UU_usage_time_stamp, so project
       * leaves (which match a project but no user) always showed usage_time=0.
       * Fall back to PR_usage_time_stamp when the leaf maps to a project,
       * so the displayed timestamp reflects the actual usage age regardless
       * of whether the node is a user, a project, or a UPP leaf (where the
       * user UU stamp wins because it's set by worker booking on every
       * project-job finish too). */
      time_stamp = user ? user.get<UU_usage_time_stamp>() :
                   project ? project.get<PR_usage_time_stamp>() : 0;

      /*
       * we want to name the Root node simply /, instead of /Root 
       * but it is possible to create nodes /project1/Root
       */
      if (!parent) {
         node_name_buffer = "/";
      } else {
         // through the format, so that a node without a name is written as "(null)" as before
         ocs::uti::sprintf_append(node_name_buffer, "%s/%s", parent_node_names, node.get<STN_name>());
      }
      node_name = node_name_buffer.c_str();

      user_name = user ? user.get<UU_name>() : "";
      project_name = project ? project.get<PR_name>() : "";
      shares = node.get<STN_shares>();
      job_count = node.get<STN_job_ref_count>();
      level = node.get<STN_proportion>();
      total = node.get<STN_adjusted_proportion>();
      lt_share = node.get<STN_m_share>();
      st_share = node.get<STN_adjusted_current_proportion>();
      actual_share = node.get<STN_actual_proportion>();
      combined_usage = node.get<STN_combined_usage>();

      if (!node.get<STN_children>() && user && project) {
         auto projl = user.get<UU_project>();
         if (projl) {
            auto upp = projl.find_first<UPP_name>(project.get<PR_name>());
            if (upp) {
               usage = upp.get<UPP_usage>();
               ltusage = upp.get<UPP_long_term_usage>();
            }
         }
      } else if (user && strcmp(user.get<UU_name>(), 
                                node.get<STN_name>())==0) {
         usage = user.get<UU_usage>();
         ltusage = user.get<UU_long_term_usage>();
      } else if (project && strcmp(project.get<PR_name>(), 
                                   node.get<STN_name>())==0) {
         usage = project.get<PR_usage>();
         ltusage = project.get<PR_long_term_usage>();
      }

      if (usage) {
         cpu = get_usage_value(usage, USAGE_ATTR_CPU);
         mem = get_usage_value(usage, USAGE_ATTR_MEM);
         io  = get_usage_value(usage, USAGE_ATTR_IO);
      } else {
         cpu = mem = io = 0;
      }

      if (ltusage) {
         ltcpu = get_usage_value(ltusage, USAGE_ATTR_CPU);
         ltmem = get_usage_value(ltusage, USAGE_ATTR_MEM);
         ltio  = get_usage_value(ltusage, USAGE_ATTR_IO);
      } else {
         ltcpu = ltmem = ltio = 0;
      }

      if (names) {
         int found=0;
         const char **name = names;
         while (*name) {
            if (strcmp(*name, node_name)==0) {
               found = 1;
            }   
            name++;
         }
         if (!found) {
            // the writer was created above and must not leak on this path
            delete writer;
            DRETURN_VOID;
         }
      }

      /* print line prefix */
      if (format->line_prefix != nullptr) {
         if (out != nullptr) {
            out->append(format->line_prefix);
         }
         if (writer != nullptr) {
            writer->StartObject();
            writer->Key("time");
            writer->Uint64(current_time);
            writer->Key("type");
            writer->String(format->line_prefix);
         }
      }

      if (format->field_names != nullptr) {
         for (const std::string_view field : ocs::uti::Tokens(format->field_names, ",")) {
            for (i = 0; i < items; i++) {
               if (field == item[i].name) {
                  print_field(out, writer, &item[i], format);
                  fields_printed++;
                  break;
               }
            }
         }
      } else {
         for (i = 0; i < items; i++) {
            print_field(out, writer, &item[i], format);
            fields_printed++;
         }
      }

      if (fields_printed) {
         if (out != nullptr) {
            ocs::uti::sprintf_append(*out, "%s", format->line_delim);
         }
         if (writer != nullptr) {
            writer->EndObject();
         }
      }

      if (writer != nullptr) {
         delete writer;
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Print a node and its subtree
 * @param out the text form is appended here, or nullptr
 * @param jsonBuffer the JSON form is appended here, or nullptr
 * @param node the node
 * @param parent the parent node, an empty handle for the root node
 * @param project the project a parent node stands for, or an empty handle
 * @param users the users
 * @param projects the projects
 * @param group_nodes print the inner nodes too, not only the leaves
 * @param names the full names of the nodes to print, nullptr terminated; nullptr prints every node
 * @param format the format
 * @param parent_node_names the full name of the parent node
 */
static void
print_nodes(std::string *out, rapidjson::StringBuffer *jsonBuffer, const ocs::tom::ConstElement<ocs::tom::STN> node,
            const ocs::tom::ConstElement<ocs::tom::STN> parent, ocs::tom::ConstElement<ocs::tom::PR> project,
            const ocs::tom::ConstList<ocs::tom::UU> users, const ocs::tom::ConstList<ocs::tom::PR> projects,
            const bool group_nodes, const char **names, const format_t *format, const char *parent_node_names) {
   DENTER(TOP_LAYER);
   ocs::tom::ConstElement<ocs::tom::UU> user;
   auto children = node.get<STN_children>();

   if (!project) {
      project = projects.find_first<PR_name>(node.get<STN_name>());
   }

   if (!children) {
      user = users.find_first<UU_name>(node.get<STN_name>());
   }

   if (group_nodes || !children) {
      print_node(out, jsonBuffer, node, user, project, names, format, parent, parent_node_names);
   }

   if (children) {
      // the full name of this node, the parent name of all its children; the root node is named simply / instead
      // of /Root, so its children get the empty parent name
      std::string node_name_buffer;
      if (parent) {
         ocs::uti::sprintf_append(node_name_buffer, "%s/%s", parent_node_names, node.get<STN_name>());
      }
      for (auto child : children) {
         print_nodes(out, jsonBuffer, child, node, project, users, projects, group_nodes, names, format,
                     node_name_buffer.c_str());
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Dump sharetree information as text and/or as JSON
 *
 * The common part of ocs_sharetree_print_append() and ocs_sharetree_print_json(), see there. Works on the
 * objects of @p snapshot, which it changes: the users of the default nodes are added to its tree, the
 * proportions are set in its nodes and, with @p decay_usage, the usage of its users and projects is decayed.
 *
 * @param out the text form is appended here, or nullptr
 * @param jsonBuffer the JSON form is appended here, or nullptr
 * @param snapshot the share tree and the objects it refers to; its tree must not be empty
 * @param group_nodes print the inner nodes too, not only the leaves
 * @param decay_usage apply the configured usage decay before printing
 * @param names the full names of the nodes to print, nullptr terminated; nullptr prints every node
 * @param format format description
 * @return nothing
 */
static void
sharetree_print(std::string *out, rapidjson::StringBuffer *jsonBuffer, ocs::ShareTreeSnapshot &snapshot,
                const bool group_nodes, const bool decay_usage, const char **names, const format_t *format) {
   DENTER(TOP_LAYER);

   uint64_t curr_time = 0;
   const auto sharetree = *snapshot.sharetree;
   const auto users = *snapshot.users;
   const auto projects = *snapshot.projects;

   /*
    * The sharetree might contain "default" nodes which have to be resolved to individual user nodes.
    * The snapshot is a copy, so its tree can take them.
    */
   ocs::ShareTree::add_all_auto_users(sharetree.front(), users, projects, *snapshot.usersets);

   /* 
    * The sharetree calculation and output uses lots of global variables
    * Better control access to them through a mutex.
    */
   ocs::uti::ScopedMutex print_lock("sharetree_printing", &mtx);

   auto root = sharetree.front();

   calculate_share_percents(root, 1.0, root.get<STN_shares>());

   if (decay_usage) {
      curr_time = sge_get_gmt64();
   }

   ocs::ShareTree::calc_proportions(sharetree, users, projects, nullptr, curr_time, &snapshot.usage_config);

   print_nodes(out, jsonBuffer, root, ocs::tom::ConstElement<ocs::tom::STN>(), ocs::tom::ConstElement<ocs::tom::PR>(),
               users, projects, group_nodes, names, format, "");

   print_lock.unlock();

   DRETURN_VOID;
}

/* ------------- public functions ---------------- */

/**
 * @brief Append a header for the sharetree dump to a string
 *
 * The header names the fields that ocs_sharetree_print_append() prints with the same format.
 *
 * @param out the string to append to; its content is kept
 * @param format format description
 * @return @p out
 *
 * @note MT-NOTE: ocs_sharetree_print_hdr_append() is MT-safe
 *
 * @see #ocs_sharetree_print_append
 */
std::string &
ocs_sharetree_print_hdr_append(std::string &out, const format_t *format) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex print_lock("sharetree_printing", &mtx);

   // the delimiters through the format, so that a missing one is written as "(null)" as before
   if (format->field_names) {
      for (const std::string_view field : ocs::uti::Tokens(format->field_names, ",")) {
         for (int i = 0; i < items; i++) {
            if (field == item[i].name) {
               ocs::uti::sprintf_append(out, "%s%s", item[i].name, format->delim);
               break;
            }
         }
      }
   } else {
      for (int i = 0; i < items; i++) {
         ocs::uti::sprintf_append(out, "%s%s", item[i].name, format->delim);
      }
   }

   ocs::uti::sprintf_append(out, "%s", format->line_delim);
   ocs::uti::sprintf_append(out, "%s", format->rec_delim);

   print_lock.unlock();
   DRETURN(out);
}

/**
 * @brief The selection of every field of a type but one
 * @tparam T the object type
 * @param excluded the field left out
 * @return the selection
 * @throw ocs::RuntimeException if there is no memory
 */
template <ocs::tom::ObjectType T>
static ocs::tom::What<T>
ocs_sharetree_what_except(const int excluded) {
   std::vector<int> fields;
   for (int i = 0; T::descriptor.e[i].nm != NoName; i++) {
      if (T::descriptor.e[i].nm != excluded) {
         fields.push_back(T::descriptor.e[i].nm);
      }
   }
   return ocs::tom::what<T>(fields);
}

/**
 * @brief Copy the share tree and the objects it refers to, for one of the reports below
 *
 * Only the copy is taken under the data store lock of the caller; the computation and the rendering of
 * ocs_sharetree_print_append() and ocs_sharetree_print_json() then work on it without one (CS-3515). The
 * values the share tree tick computes (job count, long and short term target share) are copied with the
 * tree. So are the halftime and the usage weights of the scheduler configuration, which is read from the data
 * store as well. The usage debited to the running jobs of a user or project (UU_debited_job_usage,
 * PR_debited_job_usage), one entry per job, is left out: no report reads it, and with many jobs it would be the
 * largest part of the copy and so of the time the lock is held.
 *
 * @param sharetree the share tree, may be empty
 * @param users the users
 * @param projects the projects
 * @param usersets the usersets
 * @return the copies
 * @throw ocs::RuntimeException if there is no memory
 *
 * @note MT-NOTE: ocs_sharetree_snapshot() is MT-safe if the caller holds the lock of the lists it copies
 */
ocs::ShareTreeSnapshot
ocs_sharetree_snapshot(const ocs::tom::ConstList<ocs::tom::STN> sharetree,
                       const ocs::tom::ConstList<ocs::tom::UU> users, const ocs::tom::ConstList<ocs::tom::PR> projects,
                       const ocs::tom::ConstList<ocs::tom::US> usersets) {
   DENTER(TOP_LAYER);
   ocs::ShareTreeSnapshot snapshot;
   snapshot.sharetree = sharetree.clone("copy of sharetree");
   // a selection leaves out an element whose fields cannot be copied, which happens only on an internal error;
   // the report then misses that user or project
   snapshot.users = users.select(ocs::tom::Where<ocs::tom::UU>(),
                                 ocs_sharetree_what_except<ocs::tom::UU>(UU_debited_job_usage), "copy of users");
   snapshot.projects = projects.select(ocs::tom::Where<ocs::tom::PR>(),
                                       ocs_sharetree_what_except<ocs::tom::PR>(PR_debited_job_usage),
                                       "copy of projects");
   snapshot.usersets = usersets.clone("copy of usersets");
   snapshot.usage_config = ocs::ShareTree::usage_config();
   DRETURN(snapshot);
}

/**
 * @brief Append sharetree information as text to a string
 *
 * Outputs information like times, node (user/project) names, configured
 * shares, actually received shares, targeted shares, usage information
 * like cpu, memory and io.
 * It is possible to restrict the number of fields that are output.
 * Header information and formatting can be configured.
 *
 * @param out the string to append to; its content is kept
 * @param snapshot the share tree and the objects it refers to, see ocs_sharetree_snapshot(); its tree must not
 *                 be empty. The objects are changed: the users of the default nodes are added to the tree, the
 *                 proportions are set and, with @p decay_usage, the usage is decayed.
 * @param group_nodes print the inner nodes too, not only the leaves
 * @param decay_usage apply the configured usage decay before printing, so the values are the ones the policy
 *                    currently works with
 * @param names the full names of the nodes to print, nullptr terminated; nullptr prints every node
 * @param format format description
 * @return @p out
 *
 * @note MT-NOTE: ocs_sharetree_print_append() is MT-safe
 *
 * @see #ocs_sharetree_print_hdr_append, #ocs_sharetree_print_json
 */
std::string &
ocs_sharetree_print_append(std::string &out, ocs::ShareTreeSnapshot &snapshot, const bool group_nodes,
                           const bool decay_usage, const char **names, const format_t *format) {
   sharetree_print(&out, nullptr, snapshot, group_nodes, decay_usage, names, format);
   return out;
}

/**
 * @brief Append sharetree information as JSON to a buffer, one object per node and line
 *
 * The same information as ocs_sharetree_print_append() writes as text.
 *
 * @param jsonBuffer the buffer to append to
 * @param snapshot the share tree and the objects it refers to, changed as by ocs_sharetree_print_append()
 * @param group_nodes print the inner nodes too, not only the leaves
 * @param decay_usage apply the configured usage decay before printing
 * @param names the full names of the nodes to print, nullptr terminated; nullptr prints every node
 * @param format format description; its delimiters are not used
 * @return nothing
 *
 * @note MT-NOTE: ocs_sharetree_print_json() is MT-safe
 *
 * @see #ocs_sharetree_print_append
 */
void
ocs_sharetree_print_json(rapidjson::StringBuffer &jsonBuffer, ocs::ShareTreeSnapshot &snapshot, const bool group_nodes,
                         const bool decay_usage, const char **names, const format_t *format) {
   sharetree_print(nullptr, &jsonBuffer, snapshot, group_nodes, decay_usage, names, format);
}
