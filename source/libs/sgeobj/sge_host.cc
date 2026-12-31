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
 * @brief Execution hosts: load values, resource bookings and name resolution
 *
 * A host name can be written in many forms, so anything that stores or
 * compares one resolves it first - see #sge_resolve_host.
 *
 * @see sge_host.h
 */
#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "comm/cl_commlib.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/ocs_Matcher.h"
#include "sgeobj/sge_href.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_resource_utilization.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_userset.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FreeAccess.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_HL.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_STU.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "tom/ocs_List.h"

#include "uti/ocs_Pattern.h"
#include "uti/sge.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "msg_sgeobjlib.h"
#include "msg_common.h"

#include "sge_host.h"

#include "ocs_TopologyString.h"

/**
 * @brief Find an execution host by name
 *
 * The comparison resolves host name aliases, so an alias finds the host too.
 * The list is taken as a raw handle because the callers hand in raw and typed
 * host lists alike; a list whose elements are no execution hosts finds nothing
 * and writes the run-time type error the old lookup wrote.
 *
 * @param host_list the hosts to search (EH), maybe empty (then nothing is found)
 * @param hostname the host to look for, nullptr is reported as CRITICAL and finds nothing
 * @return the host, or nullptr when it is not defined; mutable although the list is read only, as before
 */
ocs::tom::ElementData *
host_list_locate(const ocs::tom::ConstRawList host_list, const char *hostname) {
   DENTER(TOP_LAYER);

   ocs::tom::ElementData *ret = nullptr;

   if (host_list) {
      if (hostname != nullptr) {
         const ocs::tom::ConstRawElement element = host_list.front();

         if (element) {
            if (object_has_type(element, ocs::tom::EH::descriptor.e)) {
               // the lookup hands out the element for writing, as lGetElemHostRW() did on the read-only list
               ret = const_cast<ocs::tom::ElementData *>(ocs::tom::find_first(host_list, EH_name,
                                                                              ocs::tom::Host(hostname)));
            } else {
               // the old lookup on NoName: the message of lGetElemHost() and no element
               ocs::tom::missing_key_field(ocs::tom::KeyOp::FindHost, __func__, NoName, host_list.descr());
            }
         }
      } else {
         CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      }
   } else {
      /*
       * This is a normal case and no error
       * if e.g. someone tries to find a element at qmaster startup to
       * check if a certain element should be added
       */
      ret = nullptr;
   }

   DRETURN(ret);
}

/**
 * @brief Membership in a reserved host group
 *
 * CS-2438 chunk 2b. The one place that answers "is this host in
 * @admin_hosts / @submit_hosts", for both helpers below.
 * Locating the group is all this adds; the membership question itself is
 * hgroup_contains_host(), which honours the CS-2451 contract (cache when
 * there is one, tree walk when there is not) and is shared with the
 * delete-semantics check in the qmaster.
 * Both steps are O(1) in the normal case: HGRP_name carries MT_HASH, so
 * locating the group is a hash lookup, and so is the membership test
 * against HGRP_cached_hosts (HR_name, MT_HASH). That matters because this
 * runs on every GDI request -- it is the bar the classic flat AH_LIST set,
 * which was itself a hashed lookup.
 *
 * @param hostname resolved host name, normally packet->host
 * @param group_name ADMIN_HOSTGROUP or SUBMIT_HOSTGROUP
 *
 * @return true if the host is a member, directly or through nesting
 *
 * @note MT-NOTE: host_is_in_reserved_hostgroup() is MT safe -- but it reads the master list of the
 *       calling thread's data store, whose elements the mirror thread frees while
 *       merging events (CS-2633). The caller must hold that store's READ lock;
 *       on the GDI permission path that is LOCK_LISTENER.
 *
 *       A missing group answers false. The group cannot be deleted (chunk 1
 *       reserves the names) and setup_qmaster.cc re-seeds it on every startup,
 *       so this is the "qmaster is not up yet" case, not a reachable steady state.
 */
static bool
host_is_in_reserved_hostgroup(const char *hostname, const char *group_name) {
   DENTER(TOP_LAYER);

   if (hostname == nullptr) {
      DRETURN(false);
   }

   // read access as before (callers hold a read or a write lock); the matcher's cache write is atomic, see below
   const auto master_hgroup_list = ocs::DataStore::master_list_rw<SGE_TYPE_HGROUP>(true);
   /*
    * CS-2680. Not const, and that is the signature saying what happens here: a
    * hit in the matching cache advances the time of its last use, so asking
    * whether a matcher admits this host writes. The write is atomic and needs no
    * lock of its own; only a structural change of the cache takes one, and that
    * one is neither of the data store's.
    */
   const auto hgroup = master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(group_name));

   /*
    * CS-2680. Two layers, and the order is the rule rather than an optimisation.
    *
    * The enumerated membership is asked first and answers every host the qmaster
    * knows -- which is every host that exists today, so this costs exactly what
    * it cost before the feature.
    *
    * Only when it says no is the second question asked: does a matcher of this
    * group fit the name? That question exists because enumeration structurally
    * cannot answer it for the hosts that matter most here. A freshly started
    * instance appears in no object, so it cannot be in a resolved membership,
    * and the answer would be a silent no in exactly the case a matcher was
    * written for -- the node that cannot be admitted because it is not yet an
    * execution host, and cannot become one because it is not admitted.
    *
    * Neither layer resolves a name; both compare the host name the request
    * already carries.
    */
   if (hgroup_contains_host(hgroup, hostname, master_hgroup_list)) {
      DRETURN(true);
   }

   DRETURN(ocs::Matcher::admits(hgroup, hostname, master_hgroup_list));
}

/**
 * @brief Is this host an admin host?
 *
 * CS-2438. The single place this question is answered, so that the dozen
 * call sites on the GDI permission path do not each know WHERE the answer
 * lives. Mirrors manop_is_manager() (sge_manop.cc), which does the same for
 * the reserved manager userset.
 * Fetches the master list itself rather than taking it as a parameter --
 * again like manop_is_manager() -- because a caller that has to name the
 * list is a caller that has to be edited when the list changes, which is
 * exactly what this helper exists to avoid.
 *
 * @param hostname resolved host name, normally packet->host
 *
 * @return true if the host may issue admin requests
 *
 * @note MT-NOTE: host_is_admin_host() is MT safe -- but it reads the master list of the
 *       calling thread's data store, whose elements the mirror thread frees while
 *       merging events (CS-2633). The caller must hold that store's READ lock;
 *       on the GDI permission path that is LOCK_LISTENER.
 *
 *       Backed by the reserved "@admin_hosts" host group since chunk 2b. AH_LIST
 *       is no longer consulted and is no longer written: qconf -ah/-dh maintain
 *       the group (chunk 3), and an existing cluster's members arrive through the
 *       -ah replay in load_config.sh (chunk 10). The two cannot be combined --
 *       a union with AH_LIST would keep granting admin rights to a host that
 *       qconf -dh has just removed from the group.
 */
bool host_is_admin_host(const char *hostname) {
   return host_is_in_reserved_hostgroup(hostname, ADMIN_HOSTGROUP);
}

/**
 * @brief Is this host a submit host?
 *
 * CS-2438. See host_is_admin_host() above; same role, same reason for
 * fetching the master list itself, and backed by the reserved
 * "@submit_hosts" host group since chunk 2b.
 *
 * @param hostname resolved host name, normally packet->host
 *
 * @return true if the host may submit
 *
 * @note MT-NOTE: host_is_submit_host() is MT safe -- but it reads the master list of the
 *       calling thread's data store, whose elements the mirror thread frees while
 *       merging events (CS-2633). The caller must hold that store's READ lock;
 *       on the GDI permission path that is LOCK_LISTENER.
 */
bool host_is_submit_host(const char *hostname) {
   return mconf_get_allow_any_submithosts() || host_is_configured_submit_host(hostname);
}

/**
 * @brief Is this host a submit host by configuration alone?
 *
 * The same question as host_is_submit_host(), without the ALLOW_ANY_SUBMITHOSTS
 * qmaster_param (CS-2578). For everything a submit host may do with its own jobs
 * the flag is meant to apply, and host_is_submit_host() is the one to ask. This
 * one is for the places which grant more than that and must not widen with the
 * flag - killing an event client of another client, for instance.
 *
 * @param hostname resolved host name, normally packet->host
 *
 * @return true if the host is a member of the reserved "@submit_hosts" host group
 *
 * @note MT-NOTE: host_is_configured_submit_host() is MT safe
 */
bool host_is_configured_submit_host(const char *hostname) {
   return host_is_in_reserved_hostgroup(hostname, SUBMIT_HOSTGROUP);
}

/**
 * @brief Does a host list name a host by some route other than `@exec_hosts`?
 *
 * Walks the list and the host groups it references, at any depth. Two kinds of members name no host and are
 * skipped:
 * - `@exec_hosts` mirrors the execution host list, so every execution host is in it by definition. Counting it would
 *   make every execution host undeletable as soon as a queue or a host group references it (CS-2438, CS-3745).
 * - A matcher describes a set, and a host leaving that set is what the set is for (CS-2680).
 *
 * In both cases the host drops out by itself once it is deleted, and the queue instances it had only because of that
 * go with it, see host_sync_exec_hostgroup().
 *
 * @param href_list HR list, may be an empty handle
 * @param list_name name of the host group the list belongs to
 * @param hostname host being deleted
 * @param hgrp_list HGRP master list
 * @param leaving_groups names of the host groups the caller takes the host out of before it deletes the host, their
 *        own entry for it does not count; or nullptr
 * @param visited in-out: names of the host groups already walked without finding the host
 *
 * @return true if the host is named, i.e. the reference is real and must block the deletion
 */
static bool
ocs_host_list_names_host(const ocs::tom::ConstList<ocs::tom::HR> href_list, const char *list_name,
                         const char *hostname, const ocs::tom::ConstList<ocs::tom::HGRP> hgrp_list,
                         const std::vector<std::string> *leaving_groups, std::set<std::string> &visited) {
   DENTER(TOP_LAYER);

   const bool is_leaving = leaving_groups != nullptr &&
                           std::ranges::find(*leaving_groups, list_name) != leaving_groups->end();

   if (!is_leaving && href_list_locate(href_list, hostname)) {
      DRETURN(true);
   }

   for (const auto href : href_list) {
      const char *name = href.get<HR_name>();

      if (!ocs::is_hgroup_name(name) || hgroup_is_system_maintained(name)) {
         continue;
      }
      const auto hgroup = hgrp_list.find_first<HGRP_name>(ocs::tom::Host(name));

      if (hgroup) {
         const char *group_name = hgroup.get<HGRP_name>();

         if (visited.insert(group_name).second &&
             ocs_host_list_names_host(hgroup.get<HGRP_host_list>(), group_name, hostname, hgrp_list,
                                      leaving_groups, visited)) {
            DRETURN(true);
         }
      }
   }

   DRETURN(false);
}

/**
 * @brief Is a given host referenced in other objects?
 *
 * This function returns true if the given "host" is referenced
 * in a cqueue contained in "queue_list" or in a host group.
 * If this is the case than a corresponding message will be added
 * to the "answer_list".
 *
 * A host which is reached only through `@exec_hosts` or a matcher is not referenced, see
 * ocs_host_list_names_host().
 *
 * @param host EH object, may be an empty handle
 * @param answer_list AN list
 * @param queue_list CQ list, may be an empty handle
 * @param hgrp_list HGRP list (Master list), may be an empty handle
 * @param leaving_groups names of the host groups the caller takes the host out of before it deletes the host, as
 *        stored in the host groups; their own entry for the host is no reference. nullptr if there are none
 *
 * @return true if the host is referenced, else false
 */
bool host_is_referenced(const ocs::tom::ConstElement<ocs::tom::EH> host, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                        const ocs::tom::ConstList<ocs::tom::CQ> queue_list,
                        const ocs::tom::ConstList<ocs::tom::HGRP> hgrp_list,
                        const std::vector<std::string> *leaving_groups) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (host) {
      const char *hostname = host.get<EH_name>().c_str();
      std::set<std::string> visited;

      /* look at all the queue instances and figure out, if one still references
         the host we are looking for */
      for (const auto cqueue : queue_list) {
         const auto queue = cqueue.find_first_in<CQ_qinstances, QU_qhostname>(hostname);

         if (queue) {
            const char *queuename = cqueue.get<CQ_name>();

            /*
             * A queue instance the queue has only through @exec_hosts or a matcher is not a reference the
             * administrator could remove. It goes with the host.
             */
            if (!ocs_host_list_names_host(cqueue_get_hostlist(cqueue, hgrp_list),
                                          ocs_hgroup_queue_group_name(queuename).c_str(), hostname, hgrp_list,
                                          leaving_groups, visited)) {
               continue;
            }

            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_HOSTREFINQUEUE_SS, hostname, queuename);
            ret = true;
            break;
         }
      }

      /* if we have not found a reference yet, we keep looking in the host groups */
      if (!ret) {
         for (const auto hgrp_elem : hgrp_list) {
            const char *hgrp_name = hgrp_elem.get<HGRP_name>();

            /*
             * CS-2438: the reserved host groups do not count as a reference.
             *
             * They are not user configuration that a host could be "used by" --
             * they are the storage for what used to be separate lists, and
             * host_is_referenced() never looked at those lists:
             *
             *   @admin_hosts / @submit_hosts  membership is the old AH_LIST /
             *     SH_LIST. Deleting an exec host that was also an admin host
             *     always worked, and left it an admin host. Counting these here
             *     would not just change that -- it would DEADLOCK the deletion,
             *     because hgroup_mod() refuses to remove the qmaster host from
             *     @admin_hosts, so the obvious workaround is impossible.
             *   @exec_hosts  mirrors the execution host list, so it contains
             *     every exec host by definition; counting it would make every
             *     exec host permanently undeletable.
             *
             * That is about the reserved groups themselves. A user group that references @admin_hosts or
             * @submit_hosts still counts -- that is someone's configuration naming this host, and they can edit
             * it. One that references @exec_hosts does not (CS-3745): it follows the execution host list.
             */
            if (hgroup_is_reserved(hgrp_name)) {
               continue;
            }

            /*
             * CS-2677: a queue host group is not a third party naming this host
             * -- it IS the host list of its cluster queue, and the loop over the
             * queues above has already judged it, but only for queues with an
             * instance on the host.
             */
            if (hgroup_is_queue_group(hgrp_name)) {
               continue;
            }

            /* a group walked before did not name the host, or we would not be here */
            if (visited.insert(hgrp_name).second &&
                ocs_host_list_names_host(hgrp_elem.get<HGRP_host_list>(), hgrp_name, hostname, hgrp_list,
                                         leaving_groups, visited)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_HOSTREFINHGRP_SS, hostname, hgrp_name);

               ret = true;
               break;
            }
         }
      }
   }
   DRETURN(ret);
}


/**
 * @brief Resolve the host name a field holds: the part of ocs_resolve_host() that does not depend on the field
 *
 * Users write host names in whatever form they like; the object model stores
 * exactly one form per host, so a name has to be resolved before it is
 * compared or stored. A host expression is left as it is.
 *
 * @note MT-NOTE: ocs_resolve_host_name() is MT safe
 *
 * @param hostname the name the field holds, or nullptr
 * @param nm the field, for the special names sge_resolve_hostname() keeps as they are
 * @param is_string true for a string field, which a host name should not be held in any more, false for a host field
 * @param[out] unique receives the resolved name
 * @param[out] store set to true if the field is to be set to @p unique, false if it is to be left as it is
 * @return `CL_RETVAL_OK` on success, also for a host expression, which is left as it is; otherwise a commlib error
 *         code
 */
int ocs_resolve_host_name(const char *hostname, const int nm, const bool is_string, std::string &unique,
                          bool &store) {
   DENTER(TOP_LAYER);

   int ret = CL_RETVAL_OK;
   unique.clear();
   store = false;

   if (is_string && nm != CE_stringval) {
      DPRINTF("!!!!!!! ocs_resolve_host: WARNING call with old MT_STRING data type,\n");
      DPRINTF("!!!!!!! this data type should be replaced with MT_HOST data type in\n");
      DPRINTF("!!!!!!! the future! Nevertheless, just a warning! Function works fine!\n");
   }

   /* Check to find hostname only if it was not contained in expression */
   if (!ocs::is_expression(hostname)) {
      char resolved[CL_MAXHOSTNAMELEN];
      memset(resolved, 0, CL_MAXHOSTNAMELEN);
      ret = sge_resolve_hostname(hostname, resolved, nm);
      if (ret == CL_RETVAL_OK) {
         unique = resolved;
         store = true;
      }
   }

   DRETURN(ret);
}

/* MT-NOTE: sge_resolve_hostname() is MT safe */
/**
 * @brief Resolve a host name to its unique form
 *
 * A name that cannot be resolved is copied to @p unique as it is, so a caller
 * may still look up an object by the name it was given. A name of
 * `CL_MAXHOSTNAMELEN` characters or more is not: it does not fit, and a
 * truncated copy could name a different host (CS-3214), so @p unique is left
 * empty and `CL_RETVAL_HOSTNAME_LENGTH_ERROR` is returned. A missing @p hostname also leaves @p unique empty.
 *
 * @param hostname the name to resolve
 * @param[out] unique receives the resolved name; must hold `CL_MAXHOSTNAMELEN` bytes; empty for an over-long or
 *                    missing name
 * @param nm the attribute the name belongs to, which decides how strictly it is resolved
 * @return `CL_RETVAL_OK` on success, `CL_RETVAL_HOSTNAME_LENGTH_ERROR` for an over-long name, `CL_RETVAL_PARAMS`
 *         for a missing @p hostname or @p unique, otherwise a commlib error code
 */
int sge_resolve_hostname(const char *hostname, char *unique, const int nm) {
   DENTER(TOP_LAYER);

   int ret = CL_RETVAL_OK;

   if (unique == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }
   // an error return before a name has been resolved or copied leaves the result empty
   unique[0] = '\0';

   if (hostname == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   // CS-3214: never truncate - the first CL_MAXHOSTNAMELEN - 1 characters may be the name of another host
   if (strlen(hostname) >= CL_MAXHOSTNAMELEN) {
      DRETURN(CL_RETVAL_HOSTNAME_LENGTH_ERROR);
   }

   /* 
    * these "special" names are resolved:
    *    "global", "unknown", "template")
    */
   switch (nm) {
      case CE_stringval:
         if (strcmp(hostname, SGE_UNKNOWN_NAME) != 0) {
            ret = getuniquehostname(hostname, unique, 0);
         } else {
            sge_strlcpy(unique, hostname, CL_MAXHOSTNAMELEN);   // the length was checked above
         }

         break;
      case EH_name:
      case CONF_name:
         if ((strcmp(hostname, SGE_GLOBAL_NAME) != 0) &&
             (strcmp(hostname, SGE_TEMPLATE_NAME) != 0)) {
            ret = getuniquehostname(hostname, unique, 0);
         } else {
            sge_strlcpy(unique, hostname, CL_MAXHOSTNAMELEN);   // the length was checked above
         }
         break;
      default:
         ret = getuniquehostname(hostname, unique, 0);
         break;
   }

   if (ret != CL_RETVAL_OK) {
      // the length was checked above, the name fits
      sge_strlcpy(unique, hostname, CL_MAXHOSTNAMELEN);
   }

   DRETURN(ret);
}

/**
 * @brief Does an execution host refer to a complex entry at all?
 *
 * Checks the complex values with the characteristics of the resource maps, the
 * load values and the report variables, so a complex entry that any of the
 * three names cannot be deleted.
 *
 * @param this_elem the host to check (EH); an empty handle yields false
 * @param centry the complex entry to look for (CE)
 * @return true when the host refers to it
 */
bool host_is_centry_referenced(const ocs::tom::ConstElement<ocs::tom::EH> this_elem,
                               const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (this_elem) {
      const char *name = centry.get<CE_name>();
      const auto ce_values = this_elem.get<EH_consumable_config_list>();
      const auto load_list = this_elem.get<EH_load_list>();
      const auto rep_vars = this_elem.get<EH_report_variables>();

      /* 
       * centry may be referenced in 
       *    - complex_values
       *    - load_list
       *    - report_variables
       */
      if (ocs_centry_list_names_complex(ce_values, centry) || load_list.find_first<HL_name>(name) ||
          rep_vars.find_first<STU_name>(name)) {
         ret = true;
      }
   }

   DRETURN(ret);
}

/**
 * @brief Does an execution host define a value for a complex entry?
 *
 * Narrower than #host_is_centry_referenced: only the complex values and the
 * load values count, not the report variables.
 *
 * @param this_elem the host to check (EH); an empty handle yields false
 * @param centry the complex entry to look for (CE)
 * @return true when the host has a value for it
 */
bool host_is_centry_a_complex_value(const ocs::tom::ConstElement<ocs::tom::EH> this_elem,
                                    const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (this_elem) {
      const char *name = centry.get<CE_name>();
      const auto ce_values = this_elem.get<EH_consumable_config_list>();
      const auto load_list = this_elem.get<EH_load_list>();

      /* 
       * centry may be referenced in 
       *    - complex_values
       *    - load_list
       */
      if (ce_values.find_first<CE_name>(name) || load_list.find_first<HL_name>(name)) {
         ret = true;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Merge global host settings into exec hosts
 *
 * Merges settings from the global host to the exec hosts objects.
 * Currently this applies only to the report_variables attribute.
 *
 * @param this_list the exec host list to work on (EH), may be an empty handle
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: host_list_merge() is MT safe
 *
 * @see #host_merge
 */
bool host_list_merge(const ocs::tom::List<ocs::tom::EH> this_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (this_list) {
      const auto global_host = this_list.find_first<EH_name>(ocs::tom::Host(SGE_GLOBAL_NAME));

      /* we merge global settings into host settings */
      if (global_host) {
         /* for the global host, merged_report_variables == report_variables */
         global_host.set<EH_merged_report_variables>(
                                                   global_host.get<EH_report_variables>().clone(""));

         /* do merge for all hosts except global */
         for (const auto host : this_list) {
            if (host != global_host) {
               /* on error continue, but return error status */
               if (!host_merge(host, global_host)) {
                  ret = false;
               }
            }
         }
      }
   }

   DRETURN(ret);
}


/**
 * @brief Merge global host settings into an exec host
 *
 * Merges settings from the global host object into a specific exec host.
 * Use the global settings, if no host specific settings are done.
 * Currently this applies only to the report_variables attribute.
 *
 * @param host the host object to hold the merged config (EH), may be an empty handle
 * @param global_host the global host object (EH), may be an empty handle
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: host_merge() is MT safe
 *
 * @see #host_list_merge
 */
bool host_merge(const ocs::tom::Element<ocs::tom::EH> host, const ocs::tom::ConstElement<ocs::tom::EH> global_host) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (host && global_host) {
      const auto local_list = host.get<EH_report_variables>();

      /* if we have a local list: use this one */
      if (!local_list.empty()) {
         host.set<EH_merged_report_variables>(local_list.clone(""));
      } else {

         const auto global_list = global_host.get<EH_report_variables>();
         /* if we have no local list, but a global one, use this one */
         if (!global_list.empty()) {
            host.set<EH_merged_report_variables>(global_list.clone(""));
         } else {
            /* if no report variables are configured in local and global object,
             * delete the merged list.
             */
            host.set<EH_merged_report_variables>(nullptr);
         }
      }
   }

   DRETURN(ret);
}


/**
 * @brief debit a certain RSMAP id from a host
 *
 * @param host          the host to do debiting on (EH)
 * @param ce_name       name of the RSMAP complex variable
 * @param resl          the resource map object to be debited (RESL)
 * @param slots         the number of slots for which we do debiting (can be negativ in undebiting)
 * @param just_check    when != nullptr we just check if debiting would be successful and return the result here;
 *                      the host is not modified then, and an id the host configures is reported as not fitting
 *                      when its utilized and requested amounts exceed the configured one
 * @return the number of modifications done (0 or 1); in the check mode 1 when the resource is utilized on the host
 */
int host_debit_rsmap(const ocs::tom::Element<ocs::tom::EH> host, const char *ce_name,
                     const ocs::tom::ConstElement<ocs::tom::RESL> resl, const int slots, bool *just_check) {
   DENTER(TOP_LAYER);
   int mods = 0;

   const auto resource_utilization = host.get<EH_resource_utilization>();
   const auto resource = resource_utilization.find_first<RUE_name>(ce_name);

   const char *id = resl.get<RESL_value>();
   const uint32_t amount = resl.get<RESL_amount>();

   if (just_check != nullptr) {
      // only check if there is enough resources free, no booking - the host is not modified: an id
      // without a utilization entry yet counts as unused (CS-3124)
      // only when slots > 0? It is never called with slots < 0 and just_check
      if (!resource) {
         DRETURN(mods);
      }
      const auto utilized_id = resource.find_first_in<RUE_utilized_now_resource_map_list, RESL_value>(id);
      const uint32_t utilized_amount = utilized_id ? utilized_id.get<RESL_amount>() : 0;
      const auto complex_value = host.find_first_in<EH_consumable_config_list, CE_name>(ce_name);
      const auto configured_id = complex_value.find_first_in<CE_resource_map_list, RESL_value>(id);
      // an id the host does not configure is not judged here, as before; for a configured one the amounts
      // are compared without the unsigned subtraction, which never became negative (CS-3124)
      if (configured_id &&
          static_cast<uint64_t>(utilized_amount) + amount > configured_id.get<RESL_amount>()) {
         // not enough available of this id
         *just_check = false;
      }
      mods++;
      DRETURN(mods);
   }

   auto utilized_id = resource.find_first_in_rw<RUE_utilized_now_resource_map_list, RESL_value>(id);
   if (!utilized_id) {
      utilized_id = resource.emplace_back_in<RUE_utilized_now_resource_map_list, RESL_value>(id);
   }
   if (utilized_id) {
      if (slots < 0) {
         // undebit - the amount is unsigned, releasing more than is booked would wrap and
         // leave the id fully used although no job holds it
         const uint32_t utilized_amount = utilized_id.get<RESL_amount>();
         if (amount > utilized_amount) {
            ERROR(MSG_RSMAP_UNDERFLOW_SSSUU, ce_name, host.get<EH_name>().c_str(), id, amount,
                  utilized_amount);
            utilized_id.set<RESL_amount>(0);
         } else {
            utilized_id.set<RESL_amount>(utilized_amount - amount);
         }
      } else {
         // debit
         utilized_id.add<RESL_amount>(amount);
      }
      mods++;
   }

   DRETURN(mods);
}

/**
 * @brief Book or release the cores a job was bound to
 *
 * Unlike a numeric consumable, a binding is booked as a *topology string*:
 * which cores are in use matters, not how many. The booking is kept in the
 * slots resource utilization entry.
 *
 * @param[in,out] host the execution host to book on (EH)
 * @param ce_name the resource the binding belongs to
 * @param resl the topology to book, as a string list element (ST)
 * @param slots positive to book, negative to release
 * @param[out] just_check if != nullptr do not book, only report whether it would fit
 * @return the number of bookings that took place, or a negative value on error
 */
int host_debit_binding(const ocs::tom::Element<ocs::tom::EH> host, const char *ce_name,
                       const ocs::tom::ConstElement<ocs::tom::ST> resl, const int slots, bool *just_check) {
   DENTER(TOP_LAYER);

   // we book cores/threads in the resource utilization of slots
   const auto resource_utilization = host.get<EH_resource_utilization>();
   auto resource = resource_utilization.find_first<RUE_name>(ce_name);

   // add resource utilization entry if it does not exist yet
   if (!resource) {
      resource = host.emplace_back_in<EH_resource_utilization, RUE_name>(ce_name);
      resource.set<RUE_utilized_now_binding_inuse>(nullptr);
   }

   // what is currently booked and what should be booked additionally
   const char *binding_to_use = resl.get<ST_name>();
   const char *binding_in_use = resource.get<RUE_utilized_now_binding_inuse>();

#if 1
   const char *action = slots > 0 ? "add" : "del";
   if (binding_in_use != nullptr) {
      ocs::TopologyString topo_in_use(binding_in_use);
      DPRINTF("host_debit_binding: before %s\n", topo_in_use.to_product_topology_string().c_str());
   } else {
      DPRINTF("host_debit_binding: before NONE\n");
   }
   if (binding_to_use != nullptr) {
      ocs::TopologyString topo_to_use(binding_to_use);
      DPRINTF("host_debit_binding: %s    %s\n", action, topo_to_use.to_product_topology_string().c_str());
   }
#endif

   // just check if the requested change makes sense then return
   int mods = 0;
   if (just_check != nullptr) {
      if (binding_in_use == nullptr || strcmp(binding_to_use, binding_in_use) != 0) {
         *just_check = true;
         mods++;
      } else {
         *just_check = false;
      }
      DRETURN(mods);
   }

   // add/remove all cores/threads that are set in binding_to_use to binding_in_use
   ocs::TopologyString topo_now;
   const char *now_str = resource.get<RUE_utilized_now_binding_inuse>();
   if (now_str) {
      topo_now = ocs::TopologyString(now_str);
      ocs::TopologyString topo_to_use(binding_to_use);
      ocs::TopologyString::elem_mark_nodes_as_used_or_unused<RUE_utilized_now_binding_inuse>(resource, topo_now,
                                                                                           topo_to_use, slots > 0);
   } else {
      topo_now = ocs::TopologyString(binding_to_use);
      ocs::TopologyString::elem_mark_nodes_as_used_or_unused<RUE_utilized_now_binding_inuse>(resource, topo_now,
                                                                                           topo_now, slots > 0);
   }
   DPRINTF("host_debit_binding: after  %s\n", topo_now.to_product_topology_string().c_str());

   mods++;
   DRETURN(mods);
}

/**
 * @brief Should a per host consumable still be booked on this host?
 *
 * A parallel job occupies several slots on one host, but a `CONSUMABLE_HOST`
 * resource is booked once per host. The caller walks the granted slots in host
 * order and passes the same `last_hostname` each time; this answers true only
 * the first time a host is seen.
 *
 * @param[in,out] last_hostname the host of the previous call; updated on a new host
 * @param hostname the host of the current slot
 * @return true when this is the first slot on that host
 */
bool host_do_per_host_booking(const char **last_hostname, const char *hostname) {
   bool ret;

   if (sge_strnullcmp(*last_hostname, hostname) == 0) {
      // we already booked to this host - do not repeat
      ret = false;
   } else {
      // we did not yet book to this host, it is a new one
      ret = true;
      *last_hostname = hostname;
   }

   return ret;
}

/** @brief Get the topology string that is currently in use on a host
 *
 * This is used to get the topology string that is currently in use on a host. It is used for example
to check if a certain binding can be used on a host or if it would exceed the available resources.
 *
 * @param host the host to check (EH), may be an empty handle
 * @return the topology string that is currently in use on the host, empty string if no topology is in use
 */
std::string host_get_topology_in_use(const ocs::tom::ConstElement<ocs::tom::EH> host) {
   DENTER(TOP_LAYER);

   // invalid host pointer, return empty string
   if (!host) {
      DRETURN({});
   }

   // get the resource utilization of the host, if there is none, return empty string
   const auto resource_utilization = host.get<EH_resource_utilization>();
   if (!resource_utilization) {
      DRETURN({});
   }

   // get the slots resource utilization of the host, if there is none, return empty string
   const auto slots_utilization = resource_utilization.find_first<RUE_name>(SGE_ATTR_SLOTS);
   if (!slots_utilization) {
      DRETURN({});
   }

   // get the currently in use binding for slots, if there is none, return empty string
   const char *binding_inuse = slots_utilization.get<RUE_utilized_now_binding_inuse>();
   if (binding_inuse == nullptr) {
      DRETURN({});
   }

   // we have a binding in use, return the corresponding topology string
   const ocs::TopologyString topo_in_use(binding_inuse);
   DRETURN(topo_in_use.to_product_topology_string());
}
