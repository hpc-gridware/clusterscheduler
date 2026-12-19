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
 * @brief The share tree: the hierarchy the fair share policy distributes tickets over
 *
 * Each node is a user or a project and carries a share of its parent. A node
 * is addressed either by name - which need not be unique - or by its path from
 * the root, which is.
 *
 * @see sge_sharetree.h
 */

#include <algorithm>
#include <cstring>
#include <string>
#include <format>
#include <optional>
#include <vector>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/ocs_Alloc.h"

#include "tom/ocs_Types.h"

#include "sgeobj/sge_sharetree.h"
#include "sgeobj/sge_answer.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FieldException.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/ocs_ShareTreeNameIndex.h"

#include "msg_common.h"


/**
 * @brief Number a share tree node and its subtree
 *
 * @param ep the node to start at, not empty
 * @param id the id to give this node
 * @return the next unused id
 */
static int
ocs_id_sharetree_subtree(const ocs::tom::Element<ocs::tom::STN> ep, const int id) {
   DENTER(TOP_LAYER);

   int my_id = id;
   ep.set<STN_id>(my_id++);

   /* handle the children */
   for (const auto cep : ep.get<STN_children>()) {
      my_id = ocs_id_sharetree_subtree(cep, my_id);
   }

   DRETURN(my_id);
}

/**
 * @brief Number the share tree nodes
 *
 * Walks the tree from `ep` and gives every node an id, so nodes can be
 * referred to by number rather than by path.
 *
 * @param[out] alpp receives error messages
 * @param ep the node to start at, may be an empty handle
 * @param id the id to give this node
 * @return true when the whole subtree could be numbered, false for an empty @p ep
 */
bool id_sharetree(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::Element<ocs::tom::STN> ep, const int id) {
   DENTER(TOP_LAYER);

   if (!ep) {
      answer_list_add(alpp, MSG_OBJ_NOSTREEELEM, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(false);
   }

   ocs_id_sharetree_subtree(ep, id);

   DRETURN(true);
}


/**
 * @brief printf's rendering of a `%s` argument, nullptr included
 *
 * `printf("%s", nullptr)` prints `(null)` with glibc, while `os << nullptr` is
 * undefined behaviour. The two printers below went from `fprintf` to a stream
 * (CS-1841) and keep the old rendering rather than risking a crash on a node
 * without a name.
 *
 * @param s the string to write, may be nullptr
 * @return @p s, or `(null)` when @p s is nullptr
 */
static const char *
stn_cstr(const char *s) {
   return s != nullptr ? s : "(null)";
}

/**
 * @brief Print a share tree as an indented tree
 *
 * Writes `name=shares` per node, one level of indentation per depth.
 *
 * @param out    the buffer to write to
 * @param ep     the node to start at (STN), may be an empty handle
 * @param indent the string one level of depth is indented by
 * @param level  the depth `ep` sits at, 0 for the root; the recursion passes
 *               its own depth down (CS-1841: it used to live in a function
 *               local `static`, which is not reentrant and would be wrong once
 *               this runs inside qmaster)
 * @return 0 on success, -1 when `ep` is nullptr
 */
int show_sharetree(ocs::OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::STN> ep, const char *indent,
                   const int level) {
   DENTER(TOP_LAYER);

   if (!ep) {
      DRETURN(-1);
   }

   for (int i = 0; i < level; i++) {
      out.append(indent != nullptr ? indent : "");
   }
   out.format("{}={}\n", stn_cstr(ep.get<STN_name>()), ep.get<STN_shares>());
   for (const auto cep : ep.get<STN_children>()) {
      show_sharetree(out, cep, "   ", level + 1);
   }

   DRETURN(0);
}

/**
 * @brief Print a share tree node as its full path, optionally with every node below it
 *
 * Writes `path=shares` for the node, which is the form `qconf` accepts back.
 * `qconf -sstnode` prints only the node itself, `qconf -rsstnode` also every
 * node of the subtree below it, each with its own full path (CS-572).
 *
 * @param out       the buffer to write to
 * @param root      the root of the share tree (STN), may be an empty handle
 * @param path      the path of the node; "/" and "Root" (any case) name the root
 * @param recursive also print every node of the subtree below the node
 * @param index     the name index of the tree for the path search (CS-3517); nullptr makes the call use one of
 *                  its own, which the recursion shares
 * @return 0 on success, 1 when `root` is empty or `path` names no node
 *
 * @note It writes **no** diagnostic of its own. Until CS-2820 it printed "Unable
 *       to locate <path> in sharetree" to stderr, which works in a client and
 *       not in qmaster - there the line lands in the daemon's stderr and the
 *       user is left with a silent failure, the same trap CS-2799 and CS-2819
 *       hit. The return value is the whole signal now, and the caller turns it
 *       into a message where it has an answer list to put one in.
 */
int show_sharetree_path(ocs::OutputBuffer &out, const ocs::tom::Element<ocs::tom::STN> root, const char *path,
                        const bool recursive, ocs::ShareTreeNameIndex *index) {
   DENTER(TOP_LAYER);

   if (!root || path == nullptr) {
      DRETURN(1);
   }

   if (index == nullptr) {
      // the recursion resolves the path of every node below; one index serves all of them
      ocs::ShareTreeNameIndex own_index(root);
      const int ret = show_sharetree_path(out, root, path, recursive, &own_index);
      DRETURN(ret);
   }

   const bool is_root = (strcmp(path, "/") == 0) || (strcasecmp(path, "Root") == 0);
   ancestors_t ancestors{};
   const auto node = is_root ? root : search_named_node_path(root, path, &ancestors, index);
   if (!node) {
      free_ancestors(&ancestors);
      DRETURN(1);
   }

   for (int i = 0; i < ancestors.depth; i++) {
      out.append("/").append(stn_cstr(ancestors.nodes[i].get<STN_name>()));
   }
   free_ancestors(&ancestors);
   if (is_root) {
      out.format("/={}\n", node.get<STN_shares>());
   } else {
      out.format("={}\n", node.get<STN_shares>());
   }

   if (recursive) {
      for (const auto cep : node.get<STN_children>()) {
         const char *child_name = stn_cstr(cep.get<STN_name>());
         const std::string child_path = is_root ? std::format("/{}", child_name)
                                                : std::format("{}/{}", path, child_name);
         show_sharetree_path(out, root, child_path.c_str(), true, index);
      }
   }

   DRETURN(0);
}

/**
 * @brief Generate a template for a share tree node, valid as a share tree on its own
 *
 * The node is named `default` rather than `template` on purpose: `default` is
 * the catch-all that matches every user, so the offered template is a share
 * tree an administrator can accept unchanged. A leaf named `template` would be
 * rejected, since it names neither a user nor a project.
 *
 * @return the new node; the caller owns it
 */
ocs::tom::ElementPtr<ocs::tom::STN> getSNTemplate() {
   DENTER(TOP_LAYER);

   /* Use the catch-all "default" node so the offered template is a valid,
    * acceptable sharetree as-is: a single leaf named "template" would be rejected
    * (it is not a known user/project), whereas "default" matches all users. */
   auto ep = ocs::tom::ElementPtr<ocs::tom::STN>::create();
   ep->set<STN_name>("default");
   ep->set<STN_type>(0);
   ep->set<STN_id>(0);
   ep->set<STN_shares>(0);
   ep->set<STN_children>(nullptr);

   DRETURN(ep);
}


/**
 * @brief Release the node array of an ancestors structure
 *
 * The structure itself is not freed; only the array #ancestors_t::nodes points
 * at. The nodes themselves belong to the share tree and are not touched.
 *
 * @param[in,out] ancestors the structure to clean up; nullptr is ignored
 */
void free_ancestors(ancestors_t *ancestors) {
   DENTER(TOP_LAYER);
   if (ancestors != nullptr) {
      ocs::uti::destroy_array(ancestors->nodes);
   }
   DRETURN_VOID;
}


/**
 * @brief Allocate the node array of an ancestors structure
 *
 * @param[out] ancestors the structure to fill
 * @param depth how many nodes the path has
 */
static void
ocs_ancestors_alloc(ancestors_t *ancestors, const int depth) {
   DENTER(TOP_LAYER);
   ancestors->depth = depth;
   // a handle has a default member initializer, so the array is made with new[]; every handle starts empty
   ancestors->nodes = ocs::uti::create_array<ocs::tom::Element<ocs::tom::STN>>(depth);
   DRETURN_VOID;
}

namespace {
   /// the state of one path search
   struct OcsPathSearch {
      ocs::ShareTreeNameIndex *index;                       ///< the name index, nullptr to walk the tree
      std::vector<ocs::tom::Element<ocs::tom::STN>> chain;  ///< the nodes from below the root down to the current one
   };

   ocs::tom::Element<ocs::tom::STN>
   ocs_path_match_rest(OcsPathSearch &search, ocs::tom::Element<ocs::tom::STN> node, const char *path, int delim);

   /**
    * @brief Whether a node has a name
    *
    * @param node the node
    * @param name the name
    * @return true when the node has the name; a node without a name has none
    */
   bool
   ocs_path_name_is(const ocs::tom::Element<ocs::tom::STN> node, const char *name) {
      const char *node_name = node.get<STN_name>();
      return node_name != nullptr && strcmp(node_name, name) == 0;
   }

   /**
    * @brief Try a node that fits a path component: push it onto the chain and resolve the rest of the path from it
    *
    * @param search the state of the search
    * @param node the node
    * @param rest the rest of the path, after the component
    * @param delim the delimiter that preceded the component
    * @return the node the path names, or an empty handle; the chain is as before then
    */
   ocs::tom::Element<ocs::tom::STN>
   ocs_path_try(OcsPathSearch &search, const ocs::tom::Element<ocs::tom::STN> node, const char *rest,
                const int delim) {
      search.chain.push_back(node);
      const auto ret = ocs_path_match_rest(search, node, rest, delim);
      if (!ret) {
         search.chain.pop_back();
      }
      return ret;
   }

   /**
    * @brief Search a "." component in a subtree by walking it
    *
    * The node is compared; a node that fits is tried and not descended into, any other node is descended into.
    *
    * @param search the state of the search
    * @param node the root of the subtree
    * @param name the component
    * @param rest the rest of the path
    * @return the node the path names, or an empty handle; the chain is as before then
    */
   ocs::tom::Element<ocs::tom::STN>
   ocs_path_walk(OcsPathSearch &search, const ocs::tom::Element<ocs::tom::STN> node, const char *name,
                 const char *rest) {
      if (ocs_path_name_is(node, name)) {
         return ocs_path_try(search, node, rest, '.');
      }
      search.chain.push_back(node);
      for (const auto child : node.get<STN_children>()) {
         if (const auto ret = ocs_path_walk(search, child, name, rest); ret) {
            return ret;
         }
      }
      search.chain.pop_back();
      return {};
   }

   /**
    * @brief Search the nodes below a node that fit a path component and resolve the rest of the path from them
    *
    * - `*` fits every direct child; it never needs to descend, a direct child always fits.
    * - After `/` only a direct child fits. Siblings have distinct names (check_sharetree()), so the hash of the
    *   children list gives the one candidate.
    * - After `.` a node at any depth fits, in pre-order, without descending into a node that fit. The name index
    *   gives these candidates where there is one, else the subtree is walked.
    *
    * @param search the state of the search
    * @param parent the node the previous component matched, the root at the start
    * @param name the component
    * @param rest the rest of the path
    * @param delim the delimiter that preceded the component
    * @return the first node, in the order above, from which the rest resolves, or an empty handle
    */
   ocs::tom::Element<ocs::tom::STN>
   ocs_path_search_component(OcsPathSearch &search, const ocs::tom::Element<ocs::tom::STN> parent, const char *name,
                             const char *rest, const int delim) {
      const auto children = parent.get<STN_children>();
      if (strcmp(name, "*") == 0) {
         for (const auto child : children) {
            if (const auto ret = ocs_path_try(search, child, rest, delim); ret) {
               return ret;
            }
         }
         return {};
      }

      if (delim == '/') {
         ocs::tom::Element<ocs::tom::STN> child;
         try {
            child = children.find_first<STN_name>(name);
         } catch (const ocs::tom::FieldException &) {
            // two siblings of the same name, which check_sharetree() refuses: the lookup throws only where it
            // notices them (debug build, hashed list), else it gives the first; here each is tried, as the walk did
            for (const auto sibling : children) {
               if (ocs_path_name_is(sibling, name)) {
                  if (const auto ret = ocs_path_try(search, sibling, rest, delim); ret) {
                     return ret;
                  }
               }
            }
            return {};
         }
         return child ? ocs_path_try(search, child, rest, delim) : ocs::tom::Element<ocs::tom::STN>();
      }

      if (search.index != nullptr && search.index->knows(parent)) {
         ocs::tom::Element<ocs::tom::STN> ret;
         const auto size = search.chain.size();
         search.index->for_each_below(parent, name, [&](const ocs::tom::Element<ocs::tom::STN> candidate) {
            // the nodes between parent and the candidate belong to the chain as well
            search.index->path_between(parent, candidate, search.chain);
            ret = ocs_path_match_rest(search, candidate, rest, delim);
            if (!ret) {
               search.chain.resize(size);
            }
            return static_cast<bool>(ret);
         });
         return ret;
      }

      for (const auto child : children) {
         if (const auto ret = ocs_path_walk(search, child, name, rest); ret) {
            return ret;
         }
      }
      return {};
   }

   /**
    * @brief Resolve the rest of a path from a node that fit the previous component
    *
    * @param search the state of the search
    * @param node the node
    * @param path the rest of the path; empty when @p node is the node the path names
    * @param delim the delimiter in effect when @p path does not start with one (only at the start of the path)
    * @return the node the path names, or an empty handle
    */
   ocs::tom::Element<ocs::tom::STN>
   ocs_path_match_rest(OcsPathSearch &search, const ocs::tom::Element<ocs::tom::STN> node, const char *path,
                       int delim) {
      if (*path == '\0') {
         return node;
      }
      if (*path == '.' || *path == '/') {
         delim = *path++;
      }
      const char *component = path;
      while (*path != '\0' && *path != '.' && *path != '/') {
         path++;
      }
      const std::string name(component, static_cast<size_t>(path - component));
      return ocs_path_search_component(search, node, name.c_str(), path, delim);
   }
}

/**
 * @brief Find a share tree node by its path
 *
 * The path components are separated by `/` or `.`: after `/` a component names a direct child of the node the
 * path has reached, after `.` - and for a first component without separator - a node at any depth below it; `*`
 * matches any node name. Where several nodes fit, they are tried in pre-order and the first one from which the
 * rest of the path resolves wins; a node that fits a component is not searched below for the same component.
 * This identifies exactly one node even when the same name occurs several times in the tree. `/` alone names the
 * root itself; @p ancestors is left untouched then, the root has none.
 *
 * Since CS-3517 a component after `/` is looked up in the hash of the children list, and a component after `.` in
 * @p index if there is one; the result is the same as that of the walk through the tree it replaces.
 *
 * @param ep root of the tree (STN)
 * @param path the path to resolve
 * @param[out] ancestors receives the nodes from below the root down to the match;
 *             may be nullptr. The caller frees it with #free_ancestors.
 * @param index the name index of the tree, nullptr to walk the subtrees for a `.` component; it has to be kept in
 *              step with changes of the tree (ocs::ShareTreeNameIndex::add_leaf(), remove_leaf())
 * @return the node, or an empty handle when the path does not resolve
 */
ocs::tom::Element<ocs::tom::STN>
search_named_node_path(const ocs::tom::Element<ocs::tom::STN> ep, const char *path, ancestors_t *ancestors,
                       ocs::ShareTreeNameIndex *index) {
   DENTER(TOP_LAYER);
   if (!ep || path == nullptr || *path == '\0') {
      DRETURN(nullptr);
   }
   /* "/" is the root itself (CS-573): the path search below only ever matches
    * the nodes below the node it starts at, so it cannot find the root */
   if (strcmp(path, "/") == 0) {
      DRETURN(ep);
   }

   OcsPathSearch search{index, {}};
   const auto ret = ocs_path_match_rest(search, ep, path, '.');
   if (ret && ancestors != nullptr) {
      ocs_ancestors_alloc(ancestors, static_cast<int>(search.chain.size()));
      std::copy(search.chain.begin(), search.chain.end(), ancestors->nodes);
   }
   DRETURN(ret);
}



/**
 * @brief Find a node by name and record the path that led to it
 *
 * Searches depth first from `ep`; the first match wins. Fills `ancestors`
 * with the nodes from the root down to the match, in that order.
 *
 * @param ep root of the [sub]tree (STN), may be an empty handle
 * @param name the node name to look for
 * @param[out] ancestors receives the path; the caller frees it with
 *             #free_ancestors
 * @param depth the depth `ep` sits at, 1 for the root
 * @return the node, or an empty handle when no node has that name
 */
ocs::tom::Element<ocs::tom::STN>
search_ancestors(const ocs::tom::Element<ocs::tom::STN> ep, const char *name, ancestors_t *ancestors,
                 const int depth) {
   DENTER(TOP_LAYER);

   if (!ep || !name) {
      DRETURN(nullptr);
   }

   if (strcmp(ep.get<STN_name>(), name) == 0) {
      ocs_ancestors_alloc(ancestors, depth);
      ancestors->nodes[depth-1] = ep;
      DRETURN(ep);
   }

   for (const auto cep : ep.get<STN_children>()) {
      if (const auto fep = search_ancestors(cep, name, ancestors, depth+1); fep) {
         ancestors->nodes[depth-1] = ep;
         DRETURN(fep);
      }
   }

   DRETURN(nullptr);
}
