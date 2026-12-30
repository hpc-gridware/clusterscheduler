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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *   Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Execution, submit and admin hosts
 */
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Bits.h"
#include "uti/sge_hostname.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_AutoAddHosts.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Matcher.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/ocs_TopologyString.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_id.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_href.h"
#include "sgeobj/sge_manop.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sched/msg_schedd.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_HL.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_HS.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_STU.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_ID.h"
#include "sgeobj/tom/ocs_tom_LR.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "tom/ocs_List.h"

#include "comm/cl_commlib.h"
#include "comm/ocs_CommLimits.h"

#include "sched/sge_job_schedd.h"
#include "sched/sge_resource_utilization.h"
#include "sched/sge_serf.h"
#include "sched/debit.h"
#include "sched/valid_queue_user.h"

#include "spool/sge_spooling.h"
#include "spool/ocs_spool_startup.h"

#include "ocs_ReportingFileWriter.h"
#include "symbols.h"
#include "msg_common.h"
#include "msg_qmaster.h"
#include "sge_host_qmaster.h"
#include "sge_hgroup_qmaster.h"
#include "evm/sge_event_master.h"
#include "configuration_qmaster.h"
#include "sge_c_gdi.h"
#include "mail.h"
#include "ocs_CEntry.h"
#include "sge_cqueue_qmaster.h"
#include "sge_hgroup_qmaster.h"
#include "sge_userset_qmaster.h"
#include "sge_userprj_qmaster.h"
#include "reschedule.h"
#include "sge_qinstance_qmaster.h"
#include "sge_utility_qmaster.h"
#include "qmaster_to_execd.h"
#include "sge_persistence_qmaster.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_job_enforce_limit.h"

static void
exec_host_change_queue_version(const char *exechost_name, uint64_t gdi_session);

static void
master_kill_execds(ocs::gdi::Packet *packet, ocs::gdi::Task *task);

static void
host_trash_nonstatic_load_values(ocs::tom::Element<ocs::tom::EH> host);

static void
notify(ocs::tom::Element<ocs::tom::EH> lel, ocs::gdi::Packet *packet, ocs::gdi::Task *task,
       int kill_jobs, int force);

static int
verify_scaling_list(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ConstElement<ocs::tom::EH> host);

static void
host_update_categories(ocs::tom::ConstElement<ocs::tom::EH> new_hep, ocs::tom::ConstElement<ocs::tom::EH> old_hep,
                       uint64_t gdi_session);

static int
attr_mod_threshold(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::Element<ocs::tom::EH> ep,
                   ocs::tom::Element<ocs::tom::EH> new_ep, ocs::gdi::SubCommand sub_command, const char *attr_name,
                   const char *object_name, bool *changed);

/** @brief Arm the timers this host needs: load cleanup and reschedule-unknown
 *
 * Note the misspelling in the name; it is part of the interface now.
 */
void
host_initalitze_timer() {
   DENTER(TOP_LAYER);
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();

   /* initiate timer for all hosts because they start in 'unknown' state */
   if (master_ehost_list) {
      // host_list_locate() has a raw form only; the list holds execution hosts
      /* get "global" element pointer */
      const ocs::tom::ConstElement<ocs::tom::EH> global_host_elem(host_list_locate(master_ehost_list,
                                                                                    SGE_GLOBAL_NAME));

      /* get "template" element pointer */
      const ocs::tom::ConstElement<ocs::tom::EH> template_host_elem(host_list_locate(master_ehost_list,
                                                                                      SGE_TEMPLATE_NAME));

      for (const auto host : master_ehost_list) {
         if ((host != global_host_elem) && (host != template_host_elem)) {
            reschedule_add_additional_time(sge_gmt32_to_gmt64(load_report_interval(host)));
            reschedule_unknown_trigger(host);
            reschedule_add_additional_time(0);
         }
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Trash old load values
 *
 * Trash old load values in "host" element
 *
 * @param host EH element
 */
static void
host_trash_nonstatic_load_values(const ocs::tom::Element<ocs::tom::EH> host) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::HL> load_attr;
   ocs::tom::List<ocs::tom::HL> load_attr_list = host.get<EH_load_list>();
   ocs::tom::Element<ocs::tom::HL> next_load_attr = load_attr_list.front();
   while ((load_attr = next_load_attr)) {
      next_load_attr = load_attr.next();
      if (!load_attr.get<HL_is_static>()) {
         load_attr_list.erase(load_attr);
      }
   }
   DRETURN_VOID;
}

/** @brief Create a host object of a given kind, if it does not exist yet
 *
 * An execution host reporting in for the first time, or a submit host named in
 * a request, is created rather than rejected. The host is added to the host list
 * of @p target through the generic GDI add. Only the execution host list has a
 * generic add; any other target is refused by it.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param hostname the host
 * @param target which host list to add it to
 * @param monitor for monitoring qmaster threads
 * @return 0 on success, -1 on error (also when the host exists already)
 */
int
sge_add_host_of_type(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname,
                     const ocs::gdi::Target target, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   if (hostname == nullptr) {
      DRETURN(-1);
   }

   gdi_object_t *object = get_gdi_object(target);
   int ret;
   if (target == ocs::gdi::Target::EH_LIST) {
      /* prepare template */
      auto ep = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      ep->set<EH_name>(ocs::tom::Host(hostname));
      ret = ocs_gdi_add_mod<ocs::tom::EH>(packet, task, nullptr, *ep, 1, object, component_get_username(),
                                          component_get_qualified_hostname(), ocs::gdi::Command::NONE,
                                          ocs::gdi::SubCommand::NONE, nullptr, monitor);
   } else {
      ret = ocs_gdi_add_mod_unsupported(nullptr, object);
   }

   DRETURN((ret == STATUS_OK) ? 0 : -1);
}

/** @brief Create host objects for every host named in a host group but missing
 * @param packet the client request
 * @param task the GDI task being answered
 * @param this_list the host list to add to
 * @param answer_list receives messages for the caller
 * @param href_list the host references to satisfy
 * @param monitor for monitoring qmaster threads
 * @return true on success
 */
bool
host_list_add_missing_href(ocs::gdi::Packet *packet, ocs::gdi::Task *task,
                           const ocs::tom::ConstList<ocs::tom::EH> this_list,
                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                           const ocs::tom::ConstList<ocs::tom::HR> href_list, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   bool ret = true;
   for (const auto href : href_list) {
      const char *hostname = href.get<HR_name>();

      if (host_list_locate(this_list, hostname) == nullptr) {
         ret &= (sge_add_host_of_type(packet, task, hostname, ocs::gdi::Target::EH_LIST, monitor) == 0);
      }
   }
   DRETURN(ret);
}

/* ------------------------------------------------------------

   sge_del_host - deletes a host from the host_list

   if the invoking process is the qmaster the host list is
   spooled to disk

*/
/** @brief Delete a host object
 * @param packet the client request
 * @param task the GDI task being answered
 * @param hep the host
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @param target which host list it belongs to
 * @param master_hgroup_list the host groups, to check the host is not referenced
 * @param monitor for monitoring qmaster threads
 * @return STATUS_OK on success
 */
int sge_del_host(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::ConstElement<ocs::tom::EH> hep,
                 ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost, const ocs::gdi::Target target,
                 const ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::EH> ep;
   const char *host;
   char unique[CL_MAXHOSTNAMELEN];
   ocs::tom::List<ocs::tom::EH> host_list = nullptr;
   const char *name = nullptr;
   int ret;
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();
   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();

   if (!hep || !ruser || !rhost) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   switch (target) {
      case ocs::gdi::Target::EH_LIST:
         host_list = master_ehost_list;
         name = "execution host";
         break;
      default:
      DRETURN(STATUS_EUNKNOWN);
   }
   /* ep is no host element, if ep has no EH_name */
   if (!hep.has<EH_name>()) {
      ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_MISSINGFIELD_SS, ocs::tom::FieldTraits<EH_name>::info.name,
                   __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   host = hep.get<EH_name>();
   if (!host) {
      ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   ret = sge_resolve_hostname(host, unique, EH_name);
   if (ret == CL_RETVAL_HOSTNAME_LENGTH_ERROR && unique[0] == '\0') {
      // CS-3214: no host has a name this long - never look one up by a shortened name
      ERROR_ANSWER(alpp, STATUS_ESYNTAX, MSG_HOSTNAME_TOO_LONG_D, CL_MAXHOSTNAMELEN - 1);
      DRETURN(STATUS_ESYNTAX);
   }
   // any other error: the name is used as it was given, due to CR 6319231, IZ 1760

   /* check if host is in host list (host_list_locate() has a raw form only, the list holds execution hosts) */
   if ((ep = ocs::tom::Element<ocs::tom::EH>(host_list_locate(host_list, unique))) == nullptr) {
      /* may be host was not the unique hostname.
         Get the unique hostname and try to find it again. */
      if (getuniquehostname(host, unique, 0) != CL_RETVAL_OK) {
         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_CANTRESOLVEHOST_S, host);
         DRETURN(STATUS_EUNKNOWN);
      }
      /* again check if host is in host list. This time use the unique
         hostname */
      if ((ep = ocs::tom::Element<ocs::tom::EH>(host_list_locate(host_list, unique))) == nullptr) {
         ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_SGETEXT_DOESNOTEXIST_SS, name, host);
         DRETURN(STATUS_EEXIST);
      }
   }

   if (target == ocs::gdi::Target::EH_LIST &&
       host_is_referenced(hep, alpp, master_cqueue_list, master_hgroup_list)) {
      answer_list_log(alpp, false, true);
      DRETURN(STATUS_ESEMANTIC);
   }

   if (target == ocs::gdi::Target::EH_LIST && !strcasecmp(unique, SGE_GLOBAL_NAME)) {
      ERROR_ANSWER(alpp, STATUS_ESEMANTIC, SFNMAX, MSG_OBJ_DELGLOBALHOST);
      DRETURN(STATUS_ESEMANTIC);
   }

   /* remove host file and send event */
   switch (target) {
      case ocs::gdi::Target::EH_LIST: {
         // a deleted host does not report, rescheduled jobs must not wait for their old runs
         reschedule_clear_deferred_starts_of_host(ep, packet->gdi_session);

         ocs::tom::ListPtr<ocs::tom::AN> answer_list;
         sge_event_spool(&answer_list, 0, sgeE_EXECHOST_DEL,
                         0, 0, ep.get<EH_name>(), nullptr, nullptr,
                         nullptr, nullptr, nullptr, true, true, packet->gdi_session);
         answer_list_output(&answer_list);
         host_update_categories(nullptr, ep, packet->gdi_session);

         break;
      }
      case ocs::gdi::Target::NO_TARGET:
         break;
      case ocs::gdi::Target::CQ_LIST:
         break;
      case ocs::gdi::Target::JB_LIST:
         break;
      case ocs::gdi::Target::EV_LIST:
         break;
      case ocs::gdi::Target::CE_LIST:
         break;
      case ocs::gdi::Target::ORDER_LIST:
         break;
      case ocs::gdi::Target::MASTER_EVENT:
         break;
      case ocs::gdi::Target::CONF_LIST:
         break;
      case ocs::gdi::Target::PE_LIST:
         break;
      case ocs::gdi::Target::SC_LIST:
         break;
      case ocs::gdi::Target::UU_LIST:
         break;
      case ocs::gdi::Target::US_LIST:
         break;
      case ocs::gdi::Target::PR_LIST:
         break;
      case ocs::gdi::Target::STN_LIST:
         break;
      case ocs::gdi::Target::CK_LIST:
         break;
      case ocs::gdi::Target::CAL_LIST:
         break;
      case ocs::gdi::Target::SME_LIST:
         break;
      case ocs::gdi::Target::HGRP_LIST:
         break;
      case ocs::gdi::Target::RQS_LIST:
         break;
      case ocs::gdi::Target::AR_LIST:
         break;
      case ocs::gdi::Target::DUMMY_LIST:
         break;
      case ocs::gdi::Target::CAT_LIST:
         break;
      case ocs::gdi::Target::RL_LIST:
         break;
      case ocs::gdi::Target::PROCEDURE:
         break;
   }

   /* delete found host element */
   host_list.erase(ep);

   /* CS-2438 chunk 7: @exec_hosts follows the exec host list.
    *
    * CS-2753: noted, not done here. The rebuild is O(n) in the execution host
    * list and it used to run after every single removal, which made "qconf -de"
    * with a thousand names quadratic. The owner of the task does it once, through
    * ocs_host_sync_exec_hostgroup_of_task(), when all of its changes are through,
    * by which time the list has lost every host the task deletes -- which is what
    * the rebuild has to see. */
   if (target == ocs::gdi::Target::EH_LIST && task != nullptr) {
      task->exec_hostgroup_out_of_sync = true;
   }

   INFO_ANSWER(alpp, STATUS_OK, MSG_SGETEXT_REMOVEDFROMLIST_SSSS, ruser, rhost, unique, name);

   // CS-3272: a new host may take over the address at once, e.g. in a cloud
   if (target == ocs::gdi::Target::EH_LIST) {
      int forgotten = 0;
      if (ocs::comm::HostResolve::forget(unique, &forgotten) == CL_RETVAL_OK && forgotten > 0) {
         INFO(MSG_HOST_FORGOTTENINHOSTCACHE_IS, forgotten, unique);
      }
   }
   DRETURN(STATUS_OK);
}


/* ------------------------------------------------------------ */

/** @brief Check the references of an execution host to other objects
 *
 * Every name the host or the request refers to must exist: the access lists in `user_lists` and `xuser_lists`,
 * the projects in `projects` and `xprojects`, the complex attributes in `complex_values`, and, unless
 * @p sub_command removes, those in `load_scaling` and `report_variables` (a remove names what goes, so an unknown
 * name may be removed). A shortcut is a known name of a complex attribute. host_mod() calls it for a request
 * before the merge, and phase 1 of the qconf write procedure for a host read from a file, before anything of the
 * batch is written (CS-2916). Reads only the fields the element holds and changes nothing.
 *
 * @param eh the host or the request, EH
 * @param alpp receives the reason of a failure
 * @param sub_command how the request is merged, ocs::gdi::SubCommand::NONE for a whole host
 * @param object_name the name of the object type, for the messages
 * @param master_userset_list the access lists, US
 * @param master_project_list the projects, PR
 * @param master_centry_list the complex attributes, CE
 * @return true when every name exists
 */
bool
host_verify_references(const ocs::tom::ConstElement<ocs::tom::EH> eh, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                       const ocs::gdi::SubCommand sub_command, const char *object_name,
                       const ocs::tom::ConstList<ocs::tom::US> master_userset_list,
                       const ocs::tom::ConstList<ocs::tom::PR> master_project_list,
                       const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);
   const bool is_remove = (sub_command & ocs::gdi::SubCommand::REMOVE) == ocs::gdi::SubCommand::REMOVE;
   const char *host = eh.get<EH_name>();

   if (!is_remove && eh.has<EH_scaling_list>()) {
      for (const auto hs_elem : eh.get<EH_scaling_list>()) {
         const char *name = hs_elem.get<HS_name>();
         if (centry_list_locate(master_centry_list, name) == nullptr) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_OBJ_NOSCALING4HOST_SS, name, host);
            DRETURN(false);
         }
      }
   }
   if (eh.has<EH_consumable_config_list>()) {
      for (const auto attr : eh.get<EH_consumable_config_list>()) {
         const char *name = attr.get<CE_name>();
         if (centry_list_locate(master_centry_list, name) == nullptr) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_GDI_NO_ATTRIBUTE_S, name != nullptr ? name : "<noname>");
            DRETURN(false);
         }
      }
   }
   if (eh.has<EH_acl>() &&
       userset_list_validate_acl_list(eh.get<EH_acl>(), alpp, master_userset_list) != STATUS_OK) {
      DRETURN(false);
   }
   if (eh.has<EH_xacl>() &&
       userset_list_validate_acl_list(eh.get<EH_xacl>(), alpp, master_userset_list) != STATUS_OK) {
      DRETURN(false);
   }
   if (eh.has<EH_prj>() &&
       verify_project_list(alpp, eh.get<EH_prj>(), master_project_list, "projects", object_name, host) != STATUS_OK) {
      DRETURN(false);
   }
   if (eh.has<EH_xprj>() &&
       verify_project_list(alpp, eh.get<EH_xprj>(), master_project_list, "xprojects", object_name,
                           host) != STATUS_OK) {
      DRETURN(false);
   }
   if (!is_remove && eh.has<EH_report_variables>()) {
      for (const ocs::tom::ConstElement<ocs::tom::STU> var : eh.get<EH_report_variables>()) {
         const char *name = var.get<STU_name>();
         if (centry_list_locate(master_centry_list, name) == nullptr) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_UNKNOWN_RESOURCE_S, name);
            DRETURN(false);
         }
      }
   }
   DRETURN(true);
}

/** @brief Apply one attribute change to a host
 *
 * The modifier of ocs_gdi_hooks for hosts; see ocs_gdi_add_mod() for the sequence it
 * is called from.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param new_eh the host as it is to become
 * @param reduced the reduced element the client sent
 * @param add 1 for add, 0 for modify
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @param object the table entry for hosts
 * @param cmd the command being executed
 * @param sub_command what kind of modification this is
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int
host_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         const ocs::tom::Element<ocs::tom::EH> new_eh, const ocs::tom::Element<ocs::tom::EH> reduced, int add,
         const char *ruser, const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd,
         ocs::gdi::SubCommand sub_command, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const char *host;
   int nm;
   bool changed = false;
   bool update_qversion = false;
   const auto master_project_list = ocs::DataStore::master_list<SGE_TYPE_PROJECT>();
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   const auto master_ar_list = ocs::DataStore::master_list<SGE_TYPE_AR>();

   // the key field comes from the gdi_object_t table at run time, the name handling stays generic
   nm = object->key_nm;

   /* ---- EH_name: a nullptr name is refused by verify_host_name() */
   if (add) {
      new_eh.copy_if_present<EH_name>(reduced);
   }
   host = new_eh.get<EH_name>();

   /* On add, reject a host name that is unsafe as a spool path component (e.g.
    * "../../tmp/x"): host names skip verify_str_key() and are used verbatim as a
    * spool-file key, so validate at the input boundary too (CS-2364, CWE-22).
    * The flatfile spool layer has a matching defence-in-depth guard. */
   if (add && !verify_host_name(alpp, host)) {
      goto ERROR;
   }

   if (nm == EH_name) {
      bool acl_changed = false;

      /* the names the request refers to exist (also checked in phase 1 of a qconf write) */
      if (!host_verify_references(reduced, alpp, sub_command, object->object_name, master_userset_list,
                                  master_project_list, master_centry_list)) {
         goto ERROR;
      }

      /* ---- EH_scaling_list */
      if (reduced.has<EH_scaling_list>()) {
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_scaling_list, HS_name>(alpp, new_eh, reduced, sub_command, SGE_ATTR_LOAD_SCALING,
                                                        SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (verify_scaling_list(alpp, new_eh) != STATUS_OK) {
            goto ERROR;
         }
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_consumable_config_list */
      if (reduced.has<EH_consumable_config_list>()) {
         // only a change that can make a scheduled job unfit raises the queue versions (CS-3712, GE-3306)
         bool complex_values_restricted = false;
         if (attr_mod_threshold(alpp, reduced, new_eh, sub_command, SGE_ATTR_COMPLEX_VALUES, SGE_OBJ_EXECHOST,
                                &complex_values_restricted)) {
            goto ERROR;
         }
         if (complex_values_restricted) {
            update_qversion = true;
         }
      }

      /* ---- EH_acl */
      if (reduced.has<EH_acl>()) {
         DPRINTF("got new EH_acl\n");
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_acl, US_name>(alpp, new_eh, reduced, sub_command, SGE_ATTR_USER_LISTS,
                                               SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (changed) {
            acl_changed = true;
            update_qversion = true;
         }
      }

      /* ---- EH_xacl */
      if (reduced.has<EH_xacl>()) {
         DPRINTF("got new EH_xacl\n");
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_xacl, US_name>(alpp, new_eh, reduced, sub_command, SGE_ATTR_XUSER_LISTS,
                                                SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (changed) {
            acl_changed = true;
            update_qversion = true;
         }
      }


      /* ---- EH_prj */
      if (reduced.has<EH_prj>()) {
         DPRINTF("got new EH_prj\n");
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_prj, PR_name>(alpp, new_eh, reduced, sub_command, SGE_ATTR_PROJECTS, SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_xprj */
      if (reduced.has<EH_xprj>()) {
         DPRINTF("got new EH_xprj\n");
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_xprj, PR_name>(alpp, new_eh, reduced, sub_command, SGE_ATTR_XPROJECTS,
                                                SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_usage_scaling_list */
      if (reduced.has<EH_usage_scaling_list>()) {
         const ocs::tom::SublistOutcome outcome =
            attr_mod_sub_list<EH_usage_scaling_list, HS_name>(alpp, new_eh, reduced, sub_command,
                                                              SGE_ATTR_USAGE_SCALING, SGE_OBJ_EXECHOST);
         if (!outcome.ok) {
            goto ERROR;
         }
         changed = outcome.changed;
         if (changed) {
            update_qversion = true;
         }
      }

      if (reduced.has<EH_report_variables>()) {
         /* the names were checked by host_verify_references(), before the merge: attr_mod_sub_list() consumes
          * the request's sub-list, an appended name leaves it for the host's */
         if (!attr_mod_sub_list<EH_report_variables, STU_name>(alpp, new_eh, reduced, sub_command,
                                                               "report_variables", SGE_OBJ_EXECHOST).ok) {
            goto ERROR;
         }
      }

      if (acl_changed) {
         for (const auto ar : master_ar_list) {
            if (ar.get<AR_granted_slots>().find_first<JG_qhostname>(ocs::tom::Host(host))) {
               if (!sge_ar_have_users_access(nullptr, ar, host, new_eh.get<EH_acl>(),
                                             new_eh.get<EH_xacl>(), master_userset_list)) {
                  ERROR_ANSWER(alpp, STATUS_ESYNTAX, MSG_PARSE_MOD3_REJECTED_DUE_TO_AR_SU, SGE_ATTR_USER_LISTS,
                               ar.get<AR_id>());
                  goto ERROR;
               }
            }
         }
      }
   }

   if (update_qversion) {
      exec_host_change_queue_version(host, packet->gdi_session);
   }

   DRETURN(0);
   ERROR:
DRETURN(STATUS_EUNKNOWN);
}

/** @brief Write a host to the spool
 *
 * The writer of ocs_gdi_hooks for hosts.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param ep the host
 * @param object the table entry for hosts
 * @return 0 on success
 */
int
host_spool([[maybe_unused]] ocs::gdi::Packet *packet, [[maybe_unused]] ocs::gdi::Task *task,
           ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstElement<ocs::tom::EH> ep,
           [[maybe_unused]] gdi_object_t *object) {
   DENTER(TOP_LAYER);

   const char *key = ep.get<EH_name>();

   int ret = 0;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   bool dbret = spool_write_object(&answer_list, spool_get_default_context(), ep, key, SGE_TYPE_EXECHOST);
   answer_list_output(&answer_list);
   if (!dbret) {
      answer_list_add_sprintf(alpp, STATUS_EUNKNOWN,
                              ANSWER_QUALITY_ERROR,
                              MSG_PERSISTENCE_WRITE_FAILED_S,
                              key);
      ret = 1;
   }

   DRETURN(ret);
}

/**
 * @brief Rebuild `@exec_hosts` from the exec host list
 *
 * CS-2438 chunk 7. `@exec_hosts` is derived, not administered: it mirrors
 * the execution host list and is read-only for every role including manager.
 * This is the one place that fills it.
 * A full rebuild, not an incremental add/remove of the one host that
 * changed. Exec hosts are added and deleted rarely -- this is nowhere near a
 * hot path -- and a rebuild converges even if some future code path forgets
 * to call it, whereas a missed incremental update stays wrong until the next
 * qmaster restart. For a derived list, self-correcting beats cheap.
 * "global" and "template" are excluded: they are pseudo-hosts carrying
 * default values, not machines, and a queue instance on them makes no sense.
 * Not spooled, deliberately. The membership is derived from EH_LIST, which
 * IS spooled, and it is rebuilt at every qmaster startup -- writing it to
 * disk on every exec host add would be I/O for state that is reconstructed
 * anyway. The group object itself was spooled once when chunk 1 seeded it.
 * The queue instances the change creates or alters are spooled in one transaction; at the startup of the qmaster,
 * while the writes are blocked, they are recorded for the startup commit instead (CS-3623).
 *
 * @param monitor likewise
 * @param send_events false during qmaster startup, where the event system is not serving yet and setup_qmaster.cc rebuilds every cache once afterwards anyway
 * @param packet the client request
 * @param task the GDI task being answered
 *
 * @return true if the membership changed
 *
 * @note MT-NOTE: call under the write lock -- it modifies the HGRP master list
 */
bool
host_sync_exec_hostgroup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor,
                         bool send_events) {
   DENTER(TOP_LAYER);

   const uint64_t gdi_session = (packet != nullptr) ? packet->gdi_session
                                                    : ocs::SessionManager::GDI_SESSION_NONE;

   const auto master_hgroup_list = ocs::DataStore::master_list_rw<SGE_TYPE_HGROUP>();
   const auto hgrp = master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(EXEC_HOSTGROUP));

   if (hgrp == nullptr) {
      /* not seeded yet -- setup_qmaster.cc creates it and calls us afterwards */
      DRETURN(false);
   }

   const auto master_ehost_list = ocs::DataStore::master_list<SGE_TYPE_EXECHOST>();
   ocs::tom::ListPtr<ocs::tom::HR> wanted;

   for (const auto ehost : master_ehost_list) {
      const char *name = ehost.get<EH_name>();

      if (name == nullptr || strcmp(name, SGE_GLOBAL_NAME) == 0 || strcmp(name, SGE_TEMPLATE_NAME) == 0) {
         continue;
      }
      ocs_href_list_emplace(wanted, name);
   }

   /*
    * Leave the object alone when nothing changed. Every exec host modify comes
    * through host_success() too, and an unconditional lSetList() would emit an
    * HGROUP_MOD event -- and a cache recomputation for every referencing group
    * -- on each "qconf -Me", for a membership that did not move.
    */
   ocs::tom::ConstList<ocs::tom::HR> current = hgrp.get<HGRP_host_list>();
   bool changed = (current.size() != wanted.get().size());

   if (!changed) {
      for (const auto href : wanted.get()) {
         if (href_list_locate(current, href.get<HR_name>()) == nullptr) {
            changed = true;
            break;
         }
      }
   }

   if (!changed) {
      DRETURN(false);
   }

   /*
    * Queue instances have to follow the membership, exactly as they do when an
    * administrator edits an ordinary host group. hgroup_mod() gets that from the
    * cqueue machinery below; a plain lSetList() here would not, and a cluster
    * queue whose hostlist names @exec_hosts would silently stop gaining queue
    * instances for newly added exec hosts -- a desync that does NOT heal, since
    * startup reads the queues and their instances back from the spool.
    *
    * The structure mirrors hgroup_mod(): per referencing queue, resolve its
    * hostlist before and after the change, reduce the raw add/remove sets to the
    * hosts that queue actually gains or loses, and hand those to
    * cqueue_handle_qinstances() on a copy that hgroup_commit() swaps in at the
    * end. Where hgroup_mod() dechains its not-yet-installed copy in and out of
    * the master list to get the two views, this group is modified in place, so
    * the same effect comes from swapping the new member list in for the length
    * of one resolution.
    */
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   ocs::tom::ListPtr<ocs::tom::HR> add_hosts;
   ocs::tom::ListPtr<ocs::tom::HR> rem_hosts;
   bool ret;
   {
      ocs::tom::ListPtr<ocs::tom::HR> add_groups;
      ocs::tom::ListPtr<ocs::tom::HR> rem_groups;
      ret = href_list_find_diff(wanted.get(), &answer_list, current, &add_hosts, &rem_hosts,
                                &add_groups, &rem_groups);

      /* @exec_hosts holds plain hosts only -- it never nests */
   }

   /* the groups whose resolution changes: this one, plus everything above it */
   ocs::tom::ListPtr<ocs::tom::HR> occupant_groups;
   if (ret) {
      ret &= href_list_add(occupant_groups, &answer_list, EXEC_HOSTGROUP);
      ret &= hgroup_find_all_referencees(hgrp, &answer_list, master_hgroup_list, &occupant_groups);
   }

   /* ... and the groups with a matcher that captures one of the changed hosts, plus everything above them: a matcher
    * is resolved against the execution hosts, so its hosts change although nothing references @exec_hosts (CS-3745) */
   for (const auto hgroup : master_hgroup_list) {
      const ocs::tom::ConstList<ocs::tom::HR> members = hgroup.get<HGRP_host_list>();
      ocs::tom::ListPtr<ocs::tom::HR> captured;

      ret &= ocs::Matcher::expand(members, add_hosts.get(), captured, &answer_list);
      ret &= ocs::Matcher::expand(members, rem_hosts.get(), captured, &answer_list);
      if (ret && captured) {
         ret &= href_list_add(occupant_groups, &answer_list, hgroup.get<HGRP_name>());
         ret &= hgroup_find_all_referencees(hgroup, &answer_list, master_hgroup_list, &occupant_groups);
      }
   }

   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();

   for (const auto cqueue : master_cqueue_list) {
      if (!ret) {
         break;
      }
      if (!cqueue_is_a_href_referenced(cqueue, occupant_groups.get(), true)) {
         continue;
      }

      const ocs::tom::ConstList<ocs::tom::HR> cq_hostlist = cqueue_get_hostlist(cqueue, master_hgroup_list);
      ocs::tom::ListPtr<ocs::tom::HR> before_mod_list;
      ocs::tom::ListPtr<ocs::tom::HR> after_mod_list;
      ocs::tom::ListPtr<ocs::tom::HR> real_add_hosts;
      ocs::tom::ListPtr<ocs::tom::HR> real_rem_hosts;

      ret &= href_list_find_all_references(cq_hostlist, &answer_list, master_hgroup_list,
                                           &before_mod_list, nullptr);

      /* swap the new membership in just long enough to resolve the "after" view */
      wanted = hgrp.exchange<HGRP_host_list>(std::move(wanted));
      ret &= href_list_find_all_references(cq_hostlist, &answer_list, master_hgroup_list,
                                           &after_mod_list, nullptr);
      wanted = hgrp.exchange<HGRP_host_list>(std::move(wanted));

      if (ret) {
         ocs::tom::ListPtr<ocs::tom::HR> reached_rem_hosts;
         ocs::tom::ListPtr<ocs::tom::HR> reached_add_hosts;

         /* only the changed hosts this queue reaches count: @exec_hosts reaches all of them, a matcher does not */
         ret &= href_list_compare(rem_hosts.get(), &answer_list, before_mod_list.get(), nullptr,
                                  nullptr, &reached_rem_hosts, nullptr);
         ret &= href_list_compare(add_hosts.get(), &answer_list, after_mod_list.get(), nullptr,
                                  nullptr, &reached_add_hosts, nullptr);

         /* A queue that reaches none of them is left alone. Which value an attribute has for a host, and whether it is
          * ambiguous, depends on the host groups containing that host, and only the changed hosts joined or left one.
          * A queue that reaches one by another route is still refreshed, its values for that host can change. */
         if (ret && !reached_rem_hosts && !reached_add_hosts) {
            continue;
         }

         /* a host this queue keeps reaching by another route is not really lost,
          * and one it already reached is not really gained */
         ret &= href_list_compare(reached_rem_hosts.get(), &answer_list, after_mod_list.get(), &real_rem_hosts,
                                  nullptr, nullptr, nullptr);
         ret &= href_list_compare(reached_add_hosts.get(), &answer_list, before_mod_list.get(), &real_add_hosts,
                                  nullptr, nullptr, nullptr);
      }

      if (ret) {
         const ocs::tom::List<ocs::tom::CQ> pending = hgrp.get_or_create<HGRP_cqueue_list>("");
         const ocs::tom::Element<ocs::tom::CQ> new_cqueue = pending.push_back(cqueue.clone());

         {

            /*
             * hgrp as the "reduced element": cqueue_handle_qinstances() only
             * probes it for cluster queue attributes the client changed, and an
             * HGRP element yields none -- which is the truth here. No queue
             * attribute moved, only the set of hosts. refresh_all_values is true
             * for the same reason hgroup_mod() sets it: the hostlist changed, so
             * a previously unambiguous attribute value may now be ambiguous.
             */
            ret &= cqueue_handle_qinstances(packet, task, new_cqueue, &answer_list, hgrp,
                                            real_add_hosts.get(), real_rem_hosts.get(), true, monitor,
                                            master_hgroup_list, master_cqueue_list);
         }
      }
   }

   occupant_groups.reset();
   add_hosts.reset();
   rem_hosts.reset();

   if (!ret) {
      /* leave the group untouched -- a partial update is worse than none */
      hgroup_rollback_cqueues(hgrp);
      answer_list_output(&answer_list);
      ERROR(MSG_HGRP_RESERVED_NOSYNC_S, EXEC_HOSTGROUP);
      DRETURN(false);
   }

   hgrp.set<HGRP_host_list>(std::move(wanted));   /* takes ownership */

   ocs::tom::ListPtr<ocs::tom::HR> referencees;
   hgroup_refresh_caches(hgrp, master_hgroup_list, referencees);

   /*
    * CS-2680, N-C-1. The refresh above follows references, and that is not
    * enough any more: a group carrying a matcher depends on the execution host
    * list because that list is the set its patterns are resolved against, even
    * when it references nothing that mirrors it. This is the step that lets a
    * node which has just registered appear in its groups without anyone editing
    * one.
    */
   hgroup_refresh_matcher_caches(master_hgroup_list, referencees);

   if (send_events) {
      /* the pending queue copies are not part of the group's own event */
      auto pending = hgrp.exchange<HGRP_cqueue_list>(ocs::tom::ListPtr<ocs::tom::CQ>());
      sge_add_event(0, sgeE_HGROUP_MOD, 0, 0, EXEC_HOSTGROUP, nullptr, nullptr, hgrp, gdi_session);
      static_cast<void>(hgrp.exchange<HGRP_cqueue_list>(std::move(pending)));

      hgroup_send_referencee_events(referencees.get(), master_hgroup_list, gdi_session);
   }
   referencees.reset();

   /*
    * Spool the queue instances the change created or altered, before committing
    * them. The GDI route gets this from hgroup_spool(), which walks the same
    * HGRP_cqueue_list; this path does not go through the GDI object table, so it
    * has to do it itself. Without it a queue instance born from an exec host add
    * lives only in memory and is gone after the next qmaster start -- and the
    * matching delete then tries to unlink a spool file that was never written.
    *
    * The group itself is deliberately NOT spooled here: its membership is
    * derived from the execution host list and rebuilt at every startup.
    *
    * At the startup of the qmaster the writes are blocked until it has verified that it may start (CS-3623): the
    * queue instances are then recorded for the startup commit, and no transaction is opened.
    */
   if (ocs::spool::writes_blocked(spool_get_default_context())) {
      std::string key;
      for (const auto cq : hgrp.get<HGRP_cqueue_list>()) {
         for (const auto qinstance : cq.get<CQ_qinstances>()) {
            if (const uint32_t tag = qinstance.get<QU_tag>(); tag == SGE_QI_TAG_ADD || tag == SGE_QI_TAG_MOD) {
               key.clear();
               ocs::uti::sprintf_append(key, "%s/%s", cq.get<CQ_name>(), qinstance.get<QU_qhostname>().c_str());
               ocs::spool::startup_record(qinstance, SGE_TYPE_QINSTANCE, key);
            }
         }
      }
   } else {
      ocs::tom::ConstList<ocs::tom::CQ> pending_queues = hgrp.get<HGRP_cqueue_list>();
      std::string key;
      ocs::tom::ListPtr<ocs::tom::AN> spool_answer_list;
      bool spool_ok = spool_transaction(&spool_answer_list, spool_get_default_context(), STC_begin);

      answer_list_output(&spool_answer_list);

      for (const auto cq : pending_queues) {
         const char *cqname = cq.get<CQ_name>();

         if (!spool_ok) {
            break;
         }
         for (const auto qinstance : cq.get<CQ_qinstances>()) {
            const uint32_t tag = qinstance.get<QU_tag>();

            if (tag == SGE_QI_TAG_ADD || tag == SGE_QI_TAG_MOD) {
               key.clear();
               ocs::uti::sprintf_append(key, "%s/%s", cqname, qinstance.get<QU_qhostname>().c_str());

               if (!spool_write_object(&spool_answer_list, spool_get_default_context(),
                                       qinstance, key.c_str(), SGE_TYPE_QINSTANCE)) {
                  answer_list_output(&spool_answer_list);
                  spool_ok = false;
                  break;
               }
            }
         }
      }

      spool_transaction(&spool_answer_list, spool_get_default_context(),
                        spool_ok ? STC_commit : STC_rollback);
      answer_list_output(&spool_answer_list);

      if (!spool_ok) {
         WARNING(MSG_HGRP_RESERVED_NOSYNC_S, EXEC_HOSTGROUP);
      }
   }

   /* installs the modified queues and sends their QINSTANCE add/mod/del events */
   hgroup_commit(hgrp, gdi_session, monitor);

   answer_list_output(&answer_list);

   DRETURN(true);
}

/**
 * @brief Bring `@exec_hosts` back in line once a task has changed the execution host list
 *
 * CS-2753 made the writers of the execution host list only mark the task (see
 * ocs::gdi::Task::exec_hostgroup_out_of_sync) and left the rebuild to whoever
 * owns the task, once all of its changes are done. This is that step, shared by
 * every owner: the GDI worker after a request and the automatic removal of
 * execution hosts in the timer thread (CS-3606), which owns a task of its own
 * and was missed when the rebuild moved out of sge_del_host().
 *
 * The flag is cleared before the rebuild, so a rebuild that throws is not
 * repeated for the same task.
 *
 * @param packet the request the task belongs to, or a local packet without a GDI session
 * @param task the task whose changes have to be followed; nothing is done for nullptr
 * @param monitor for monitoring qmaster threads
 *
 * @return true if the membership of `@exec_hosts` changed
 *
 * @note MT-NOTE: call under the global write lock, like host_sync_exec_hostgroup()
 */
bool
ocs_host_sync_exec_hostgroup_of_task(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   if (task == nullptr || !task->exec_hostgroup_out_of_sync) {
      DRETURN(false);
   }
   task->exec_hostgroup_out_of_sync = false;

   DRETURN(host_sync_exec_hostgroup(packet, task, monitor, true));
}

/** @brief Announce a host change once it is safely spooled
 *
 * The on_success of ocs_gdi_hooks for hosts.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param ep the host as it now is
 * @param old_ep the host as it was, or nullptr on add
 * @param object the table entry for hosts
 * @param post what is left for after the last object of the request, unused
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int
host_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::EH> ep,
             const ocs::tom::ConstElement<ocs::tom::EH> old_ep, gdi_object_t *object,
             [[maybe_unused]] ocs_gdi_post_processing *post, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();

   // the key field comes from the table at run time; the table uses host_success() for EH_LIST alone
   switch (object->key_nm) {
      case EH_name: {
         const char *host = ep.get<EH_name>();
         int global_host = !strcmp(SGE_GLOBAL_NAME, host);

         if (global_host) {
            host_list_merge(master_ehost_list);
         } else {
            const ocs::tom::ConstElement<ocs::tom::EH> global_ep =
                    master_ehost_list.find_first<EH_name>(ocs::tom::Host(SGE_GLOBAL_NAME));
            host_merge(ep, global_ep);
         }

         host_update_categories(ep, old_ep, packet->gdi_session);
         sge_add_event(0, old_ep ? sgeE_EXECHOST_MOD : sgeE_EXECHOST_ADD, 0, 0, host, nullptr, nullptr, ep,
                       packet->gdi_session);

         /* CS-2438 chunk 7: @exec_hosts follows the exec host list. Marked for
          * MOD too, not just ADD -- the sync is a no-op when the membership did
          * not move, and that is cheaper than reasoning about which modify paths
          * can rename a host.
          *
          * CS-2753: marked rather than done, see sge_del_host(). The add side had
          * the same problem: one rebuild per element, even though "qconf -Ae" hands
          * the qmaster every host in a single request. */
         if (task != nullptr) {
            task->exec_hostgroup_out_of_sync = true;
         }
      }
         break;

   }

   DRETURN(0);
}

/* ------------------------------------------------------------ */

/** @brief Mark a host as unreachable and everything on it as unknown
 *
 * Called when the execution daemon stops answering. The jobs are not deleted -
 * the host may come back with them still running - but the queue instances go
 * into the unknown state so the scheduler stops sending work there.
 *
 * @param hep the execution host
 * @param gdi_session the session the change belongs to
 */
void
sge_mark_unheard(const ocs::tom::Element<ocs::tom::EH> hep, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   const char *host;
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();

   host = hep.get<EH_name>();

   if (cl_com_remove_known_endpoint_from_name(host, to_cstr(EXECD), 1) == CL_RETVAL_OK) {
      DEBUG("set %s/%s/%d to unheard\n", host, to_cstr(EXECD), 1);
   }

   if (hep.get<EH_lt_heard_from>() != 0) {
      host_trash_nonstatic_load_values(hep);
      cqueue_list_set_unknown_state(master_cqueue_list, host, true, true, gdi_session);

      hep.set<EH_lt_heard_from>(0);

      // the host does not report any more, rescheduled jobs must not wait for their old runs
      reschedule_clear_deferred_starts_of_host(hep, gdi_session);

      /* add a trigger to enforce limits when they are exceeded */
      sge_host_add_enforce_limit_trigger(host);

      /* hedeby depends on this event */
      sge_add_event(0, sgeE_EXECHOST_MOD, 0, 0, host, nullptr, nullptr, hep, gdi_session);
   }

   DRETURN_VOID;
}

/* ----------------------------------------

   updates global and host specific load values
   using the load report list lp
*/
/** @brief Store the load values an execution host just reported
 * @param rhost the host as it identified itself
 * @param real_host its resolved name
 * @param lp the reported load values
 * @param gdi_session the session the change belongs to
 */
void
sge_update_load_values(const char *rhost, const char* real_host, const ocs::tom::List<ocs::tom::LR> lp,
                       const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::EH> *hepp = nullptr;
   ocs::tom::Element<ocs::tom::EH> global_ep = nullptr;
   ocs::tom::Element<ocs::tom::EH> host_ep = nullptr;
   ocs::tom::Element<ocs::tom::EH> real_ep = nullptr;
   bool statics_changed = false;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();

   /* JG: TODO: this time should better come with the report.
    *           it is the time when the reported values were valid.
    */
   uint64_t now = sge_get_gmt64();

   ocs::tom::Element<ocs::tom::EH> host_ep_eh = master_ehost_list.find_first<EH_name>(ocs::tom::Host(rhost));
   if (host_ep_eh == nullptr) {
      /* report from unknown host arrived, ignore it */
      DRETURN_VOID;
   }

   // get real host element if we handle a simulated host
   if (real_host != nullptr) {
      real_ep = master_ehost_list.find_first<EH_name>(ocs::tom::Host(real_host));
   }

   /* 
    * if rhost is unknown set him to known
    */
   if (host_ep_eh.get<EH_lt_heard_from>() == 0) {
      cqueue_list_set_unknown_state(master_cqueue_list, rhost, true, false, gdi_session);

      /* remove a trigger to enforce limits when they are exceeded */
      sge_host_remove_enforce_limit_trigger(rhost);

      host_ep_eh.set<EH_lt_heard_from>(sge_get_gmt64());
   }

   host_ep = nullptr;
   /* loop over all received load values */
   for (const auto ep : lp) {
      // the full topology string of a topology load value, stored once the host of the value is known
      std::optional<std::string> internal_topology;

      /* get name, value and other info */
      const char *name = ep.get<LR_name>();
      const char *value = ep.get<LR_value>();
      const char *host = ep.get<LR_host>();
      uint32_t global = ep.get<LR_global>();
      uint32_t is_static = ep.get<LR_is_static>();

      /* erroneous load report */
      if (!name || !value || !host) {
         continue;
      }

      /* handle global or exec host? */
      if (global) {
         hepp = &global_ep;
      } else {
         hepp = &host_ep;
      }

      // The topology string that we receive from execd contains more information than we need
      // Filter the information and only keep the topology string as load value
      // Store the full string in the host element
      if (strcmp(LOAD_ATTR_TOPOLOGY, name) == 0) {
         // If we have a real host (simulated host case), get the topology from the internally stored full string
         if (real_ep != nullptr) {
            value = real_ep.get<EH_internal_topology>();
         }

         // Keep the original value for the host element and a product-specific version as load value; the host
         // element is the one of this load value, known only after the host lookup below (CS-3192)
         ocs::TopologyString topology(value);
         internal_topology = topology.to_string(true, true, true, false, false, false);
         ep.set<LR_value>(topology.to_product_topology_string().c_str());
         value = ep.get<LR_value>();
      }

      /* update load value list of reported host */
      if (*hepp == nullptr || sge_hostcmp(host, hepp->get<EH_name>()) != 0) {
         if (*hepp != nullptr) {
            /* we have a host change, send events for the previous one */
            sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                            0, 0, hepp->get<EH_name>(), nullptr, nullptr,
                            host_ep, nullptr, nullptr, true, statics_changed, gdi_session);
            ocs::ReportingFileWriter::create_host_records(&answer_list, *hepp, now);
            statics_changed = false;
         }

         /* get the new host */
         *hepp = master_ehost_list.find_first<EH_name>(ocs::tom::Host(host));
         if (*hepp == nullptr) {
            INFO(MSG_CANT_ASSOCIATE_LOAD_SS, rhost, host);
            continue;
         }
      }

      // the full topology string goes to the host this load value belongs to (CS-3192)
      if (internal_topology) {
         hepp->set<EH_internal_topology>(internal_topology->c_str());
      }

      if (is_static == 2) {
         /* remove old load value */
         const ocs::tom::Element<ocs::tom::HL> lep = hepp->find_first_in_rw<EH_load_list, HL_name>(name);

         if (lep) {
            hepp->get<EH_load_list>().erase(lep);
         }
      } else {
         /* add a new load value */
         ocs::tom::Element<ocs::tom::HL> lep = hepp->find_first_in_rw<EH_load_list, HL_name>(name);
         if (lep == nullptr) {
            lep = hepp->emplace_back_in<EH_load_list, HL_name>(name);
            DPRINTF("%s: adding load value: " SFQ " = " SFQ "\n", host, name, value);
            if (is_static == 1) {
               statics_changed = true;
            }
         } else {
            /* replace an existing load value */
            if (is_static == 1) {
               if (sge_strnullcmp(value, lep.get<HL_value>()) != 0) {
                  statics_changed = true;
               }
            }
         }

         /* copy value */
         lep.set<HL_value>(value);
         lep.set<HL_last_update>(now);
         lep.set<HL_is_static>(is_static);
      }
   }

   /*
   ** if static load values (eg arch) have changed
   ** then spool
   */
   if (hepp != nullptr && *hepp != nullptr) {
      sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                      0, 0, hepp->get<EH_name>(), nullptr, nullptr,
                      *hepp, nullptr, nullptr, true, statics_changed, gdi_session);

      ocs::ReportingFileWriter::create_host_records(&answer_list, *hepp, now);
   }

   if (global_ep) {
      sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                      0, 0, SGE_GLOBAL_NAME, nullptr, nullptr,
                      global_ep, nullptr, nullptr, true, false, gdi_session);
      ocs::ReportingFileWriter::create_host_records(&answer_list, global_ep, now);
   }
   answer_list_output(&answer_list);

   DRETURN_VOID;
}


/** @brief Drop load values that have outlived their configured lifetime
 *
 * A value nobody refreshes must not go on influencing scheduling for ever;
 * registered as a #TYPE_LOAD_VALUE_CLEANUP_EVENT.
 *
 * @param anEvent the timed event that fired
 * @param monitor for monitoring qmaster threads
 */
void
sge_load_value_cleanup_handler(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const char *host;
   uint64_t timeout;
   uint64_t now = sge_get_gmt64();
   bool simulate_execds = mconf_get_simulate_execds();

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_WRITE, monitor);

   const auto master_exechost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();

   // host_list_locate() has a raw form only; the list holds execution hosts
   /* get "global" element pointer */
   const ocs::tom::ConstElement<ocs::tom::EH> global_host_elem(host_list_locate(master_exechost_list,
                                                                                 SGE_GLOBAL_NAME));
   /* get "template" element pointer */
   const ocs::tom::ConstElement<ocs::tom::EH> template_host_elem(host_list_locate(master_exechost_list,
                                                                                   SGE_TEMPLATE_NAME));
   /* take each host including the "global" host */
   for (const auto hep : master_exechost_list) {
      unsigned long last_heard;
      if (hep == template_host_elem || hep == global_host_elem) {
         continue;
      }

      host = hep.get<EH_name>();

      /* do not trash load values of simulated hosts */
      if (simulate_execds) {
         ocs::tom::ConstElement<ocs::tom::CE> load_report_host =
                 hep.find_first_in<EH_consumable_config_list, CE_name>("load_report_host");
         if (load_report_host != nullptr) {
            const char *real_host = load_report_host.get<CE_stringval>();
            if (real_host != nullptr && sge_hostcmp(real_host, host) != 0) {
               DPRINTF("skip trashing load values for host %s simulated by %s\n", host, real_host);
               continue;
            }
         }
      }

      if (hep.get<EH_lt_heard_from>() == 0) {
         /* host is already unknown, nothing to trash */
         continue;
      }

      cl_commlib_get_last_message_time((cl_com_get_handle(to_cstr(QMASTER), 0)),
                                       host, to_cstr(EXECD), 1, &last_heard);


      timeout = host_unheard_timeout(hep);
      if (now <= sge_gmt32_to_gmt64((uint32_t)last_heard) + timeout) {
         continue;
         /* host is known, nothing to trash */
      }

      hep.set<EH_lt_heard_from>(0);

      // the host does not report any more, rescheduled jobs must not wait for their old runs
      reschedule_clear_deferred_starts_of_host(hep, ocs::SessionManager::GDI_SESSION_NONE);

      /* take each load value */
      host_trash_nonstatic_load_values(hep);

      /* set all queues residing at this host in unknown state */
      cqueue_list_set_unknown_state(master_cqueue_list, host, true, true, ocs::SessionManager::GDI_SESSION_NONE);

      /* add a trigger to enforce limits when they are exceeded */
      sge_host_add_enforce_limit_trigger(host);

      /* hedeby depends on this event */
      sge_add_event(0, sgeE_EXECHOST_MOD, 0, 0, host, nullptr, nullptr, hep, ocs::SessionManager::GDI_SESSION_NONE);

      /* initiate timer for this host because they turn into 'unknown' state */
      reschedule_unknown_trigger(hep);
   }

   mconf_set_new_config(false);

   global_lock.unlock();

   DRETURN_VOID;
}

/** @brief How often this host is expected to report its load
 * @param hep the execution host
 * @return the interval in seconds
 */
uint32_t
load_report_interval(const ocs::tom::Element<ocs::tom::EH> hep) {
   DENTER(TOP_LAYER);

   uint32_t timeout;
   const char *host;

   host = hep.get<EH_name>();

   /* cache load report interval in exec host to prevent host name resolving each epoch */
   timeout = hep.get<EH_load_report_interval>();
   if (mconf_is_new_config() || timeout == 0) {
      const auto conf_entry = ocs_get_configuration_entry_by_name(host, "load_report_time");

      if (conf_entry != nullptr) {
         if (parse_ulong_val(nullptr, &timeout, ocs::CEntry::Type::TIME, conf_entry->get<CF_value>()) == 0) {
            ERROR(MSG_OBJ_LOADREPORTIVAL_SS, host, conf_entry->get<CF_value>());
            timeout = 120;
         }
      }

      DPRINTF("%s: load value timeout for host %s is " sge_u32 "\n", __func__, host, timeout);

      hep.set<EH_load_report_interval>(timeout);
   }

   DRETURN(timeout);
}

/**
 * @brief How long may sge_qmaster not hear from the execd of a host?
 *
 * An idle sge_execd contacts sge_qmaster only once per load_report_time. A host is taken as
 * unheard when sge_qmaster has not heard from it for 3 load report intervals, but not before
 * max_unheard has passed.
 *
 * @param hep the execution host (EH), its load report interval is cached in it
 * @return the timeout in microseconds
 */
uint64_t
host_unheard_timeout(const ocs::tom::Element<ocs::tom::EH> hep) {
   DENTER(TOP_LAYER);

   uint64_t timeout = sge_gmt32_to_gmt64(std::max(load_report_interval(hep) * 3,
                                                  mconf_get_max_unheard()));

   DRETURN(timeout);
}

/** @brief Increase the version of the queue instances on a host whose configuration changed
 *
 * @param exechost_name the host, or "global" for every queue instance
 * @param gdi_session the session the change belongs to
 */
static void
exec_host_change_queue_version(const char *exechost_name, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   bool change_all = (strcasecmp(exechost_name, SGE_GLOBAL_NAME) == 0) ? true : false;
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();

   // increase the version of one queue instance and announce it
   auto change_qinstance = [gdi_session](const ocs::tom::Element<ocs::tom::QU> qinstance, const char *name) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      DPRINTF(SFQ " has changed. Increasing qversion of" SFQ "\n", name, qinstance.get<QU_full_name>());
      qinstance_increase_qversion(qinstance);
      sge_event_spool(&answer_list, 0, sgeE_QINSTANCE_MOD,
                      0, 0, qinstance.get<QU_qname>(),
                      qinstance.get<QU_qhostname>(), nullptr,
                      qinstance, nullptr, nullptr, true, false, gdi_session);
      answer_list_output(&answer_list);
   };

   for (const auto cqueue : master_cqueue_list) {
      const ocs::tom::List<ocs::tom::QU> qinstance_list = cqueue.get<CQ_qinstances>();

      if (change_all) {
         for (const auto qinstance : qinstance_list) {
            change_qinstance(qinstance, SGE_GLOBAL_NAME);
         }
      } else {
         for (const auto qinstance : qinstance_list.find_all<QU_qhostname>(ocs::tom::Host(exechost_name))) {
            change_qinstance(qinstance, exechost_name);
         }
      }
   }

   DRETURN_VOID;
}

/****
 **** ocs::gdi::Client::sge_gdi_kill_exechost
 ****
 **** prepares the killing of an exechost (or all).
 **** Actutally only the permission is checked here
 **** and master_kill_execds is called to do the work.
 ****/
/** @brief Handle a request to shut execution daemons down
 * @param packet the client request
 * @param task the GDI task being answered
 */
void
sge_gdi_kill_exechost(ocs::gdi::Packet *packet, ocs::gdi::Task *task) {
   DENTER(GDI_LAYER);

   if (!manop_is_manager(packet)) {
      ERROR_ANSWER(&(task->answer_list), STATUS_ENOMGR, SFNMAX, MSG_OBJ_SHUTDOWNPERMS);
      DRETURN_VOID;
   }

   master_kill_execds(packet, task);
   DRETURN_VOID;
}

/** @brief Tell execution daemons to terminate
 *
 * The request data is an ID list. If the first ID_str is nullptr, every
 * execd is killed; otherwise every ID_str names an execd to kill. If ID_force
 * is 1, the jobs are killed too, if it is 0 they are not.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 */
static void
master_kill_execds(ocs::gdi::Packet *packet, ocs::gdi::Task *task) {
   DENTER(TOP_LAYER);

   int kill_jobs;
   char host[CL_MAXHOSTNAMELEN];
   const char *hostname;
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();
   // the request data is structure checked in the listener (CS-3125)
   const ocs::tom::ConstList<ocs::tom::ID> data_list(task->data_list);

   if (data_list.front().get<ID_str>() == nullptr) {
      /* this means, we have to kill every execd. */

      kill_jobs = data_list.front().get<ID_force>() ? 1 : 0;
      /* walk over exechost list and send every exechosts execd a
         notification */
      for (const auto lel : master_ehost_list) {
         hostname = lel.get<EH_name>();
         if (strcmp(hostname, SGE_TEMPLATE_NAME) && strcmp(hostname, SGE_GLOBAL_NAME)) {
            notify(lel, packet, task, kill_jobs, 0);

            /* RU: */
            /* initiate timer for this host which turns into unknown state */
            reschedule_unknown_trigger(lel);
         }
      }
      if (task->answer_list->size() == 0) {
         /* no exechosts have been killed */
         DPRINTF(MSG_SGETEXT_NOEXECHOSTS);
         INFO_ANSWER(&(task->answer_list), STATUS_OK, SFNMAX, MSG_SGETEXT_NOEXECHOSTS);
      }
   } else {
      /* only specified exechosts should be killed. */

      /* walk over list with execd's to kill */
      for (const auto rep : data_list) {
         if ((getuniquehostname(rep.get<ID_str>(), host, 0)) != CL_RETVAL_OK) {
            WARNING_ANSWER(&(task->answer_list), STATUS_ESEMANTIC, MSG_SGETEXT_CANTRESOLVEHOST_S, rep.get<ID_str>());
         } else {
            // host_list_locate() has a raw form only; the list holds execution hosts
            const ocs::tom::Element<ocs::tom::EH> lel(host_list_locate(master_ehost_list, host));
            if (lel) {
               kill_jobs = rep.get<ID_force>() ? 1 : 0;
               /*
               ** if a host name is given, then a kill is forced
               ** this means that even if the host is unheard we try
               ** to kill it
               */
               notify(lel, packet, task, kill_jobs, 1);
               /* RU: */
               /* initiate timer for this host which turns into unknown state */
               reschedule_unknown_trigger(lel);
            } else {
               WARNING_ANSWER(&(task->answer_list), STATUS_ESEMANTIC, MSG_SGETEXT_ISNOEXECHOST_S, host);
            }
         }
      }
   }
   DRETURN_VOID;
}


/** @brief Notify sge_execd on a host to shut down
 *
 * @param lel the execution host
 * @param packet the client request
 * @param task the GDI task being answered
 * @param kill_jobs whether the jobs on the host are killed too
 * @param force whether to try even when the execd is not known to be alive
 *
 * @return nothing
 */
static void
notify(const ocs::tom::Element<ocs::tom::EH> lel, ocs::gdi::Packet *packet, ocs::gdi::Task *task,
       const int kill_jobs, const int force) {
   DENTER(TOP_LAYER);

   const char *action_str = kill_jobs ? MSG_NOTIFY_SHUTDOWNANDKILL : MSG_NOTIFY_SHUTDOWN;
   const char *hostname = lel.get<EH_name>();

   unsigned long last_heard_from;
   cl_commlib_get_last_message_time((cl_com_get_handle(to_cstr(QMASTER), 0)),
                                    hostname, to_cstr(EXECD), 1, &last_heard_from);
   bool execd_alive = last_heard_from > 0;

   if (!force && !execd_alive) {
      WARNING_ANSWER(&(task->answer_list), STATUS_ESEMANTIC, MSG_OBJ_NOEXECDONHOST_S, hostname);
   } else {
      int result = host_notify_about_kill(lel, kill_jobs);
      if (result != 0) {
         ERROR_ANSWER(&(task->answer_list), STATUS_EDENIED2HOST, MSG_COM_NONOTIFICATION_SSS, action_str,
                      (execd_alive ? "" : MSG_OBJ_UNKNOWN), hostname);
      } else {
         INFO_ANSWER(&(task->answer_list), STATUS_OK, MSG_COM_NOTIFICATION_SSS, action_str,
                     (execd_alive ? "" : MSG_OBJ_UNKNOWN), hostname);
      }
      if (const auto last = task->answer_list->back()) {
         DPRINTF("%s\n", last.get<AN_text>());
      }
   }

   if (kill_jobs) {
      // reused for every mail
      std::string sge_mail_subj;
      std::string sge_mail_body;

      /* mark killed jobs as deleted */
      const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
      for (const auto jep : master_job_list) {
         ocs::tom::ConstList<ocs::tom::MR> mail_users = jep.get<JB_mail_list>();
         uint32_t mail_options = jep.get<JB_mail_options>();

         for (const auto jatep : jep.get<JB_ja_tasks>()) {
            ocs::tom::ConstList<ocs::tom::JG> gdil = jatep.get<JAT_granted_destin_identifier_list>();
            if (gdil != nullptr) {
               if (sge_hostcmp(gdil.front().get<JG_qhostname>(), hostname) == 0) {
                  /*   send mail to users if requested                  */
                  if (ocs::uti::has_all(mail_options, MAIL_AT_ABORT) &&
                      !ocs::uti::has_all(jatep.get<JAT_state>(), JDELETED)) {
                     uint32_t jep_JB_job_number;
                     const char *jep_JB_job_name;

                     jep_JB_job_number = jep.get<JB_job_number>();
                     jep_JB_job_name = jep.get<JB_job_name>();

                     ocs::uti::sprintf_assign(sge_mail_subj, MSG_MAIL_JOBKILLEDSUBJ_US, jep_JB_job_number,
                                              jep_JB_job_name);
                     ocs::uti::sprintf_assign(sge_mail_body, MSG_MAIL_JOBKILLEDBODY_USS, jep_JB_job_number,
                                              jep_JB_job_name, hostname);
                     mail_to_users(QMASTER, mail_users, sge_mail_subj.c_str(), sge_mail_body.c_str(),
                                   "job abortion");
                  }

                  /* this job has the killed exechost as master host */
                  uint32_t state = jatep.get<JAT_state>();
                  state = ocs::uti::set_bits(state, JDELETED);
                  jatep.set<JAT_state>(state);

                  /* spool job and propagate state change to event clients */
                  ocs::tom::ListPtr<ocs::tom::AN> answer_list;
                  sge_event_spool(&answer_list, 0, sgeE_JATASK_MOD, jep.get<JB_job_number>(),
                                  jatep.get<JAT_task_number>(), nullptr, nullptr, nullptr,
                                  jep, jatep, nullptr, true, true, 0);
                  answer_list_output(&answer_list);
               }
            }
         }
      }
   }

   sge_mark_unheard(lel, packet->gdi_session);

   DRETURN_VOID;
}


/** @brief Marks an execution host as one that added itself to the cluster
 *
 * The time of the registration is stored in EH_auto_added_time, which is spooled, so that the
 * host is still known to have been added automatically after a restart of the master daemon.
 * A host which an administrator added keeps the value 0.
 *
 * @param hep the execution host to mark
 * @param gdi_session the GDI session of the execution daemon registration
 */
static void
host_mark_as_auto_added(const ocs::tom::Element<ocs::tom::EH> hep, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   hep.set<EH_auto_added_time>(sge_get_gmt64());

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD, 0, 0, hep.get<EH_name>(),
                   nullptr, nullptr, hep, nullptr, nullptr, true, true, gdi_session);
   answer_list_output(&answer_list);

   DRETURN_VOID;
}

/** @brief Adds an execution host which added itself to the cluster to a host group
 *
 * The host group is created if it does not exist yet, else the host is appended to its host list.
 * Queue instances for the new host appear through the host group resolution of the cluster queues
 * which use the host group, nothing has to be done for them here.
 *
 * @param packet the GDI packet of the execution daemon registration
 * @param task the GDI task of the execution daemon registration
 * @param hostname name of the host to add
 * @param hgroup_name name of the host group, including the leading @ character
 * @param monitor for monitoring qmaster threads
 * @return true if the host is part of the host group, false on error
 */
static bool
host_add_to_hgroup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname,
                   const char *hgroup_name, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   const auto old_hgroup = master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(hgroup_name));
   int add = old_hgroup == nullptr ? 1 : 0;
   ocs::tom::ListPtr<ocs::tom::HR> href_list;

   if (add == 0) {
      // the host can already be part of the host group, e.g. when it was removed from the exec host
      // list but not from the host group
      if (old_hgroup.get<HGRP_host_list>().find_first<HR_name>(ocs::tom::Host(hostname)) != nullptr) {
         DPRINTF("host " SFQ " is already part of host group " SFQ "\n", hostname, hgroup_name);
         DRETURN(true);
      }
      href_list = old_hgroup.get<HGRP_host_list>().clone();
   }
   ocs_href_list_emplace(href_list, hostname);

   bool ret = true;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   auto hgroup = hgroup_create(&answer_list, hgroup_name, std::move(href_list), true);
   if (hgroup == nullptr) {
      ret = false;
   } else {
      gdi_object_t *object = get_gdi_object(ocs::gdi::Target::HGRP_LIST);

      if (ocs_gdi_add_mod<ocs::tom::HGRP>(packet, task, &answer_list, *hgroup, add, object,
                                          component_get_username(), component_get_qualified_hostname(),
                                          ocs::gdi::Command::NONE, ocs::gdi::SubCommand::NONE,
                                          nullptr, monitor) != STATUS_OK) {
         ret = false;
      }
   }
   answer_list_output(&answer_list);

   DRETURN(ret);
}

/** @brief The host groups the automatic removal takes a host out of
 *
 * These are all host groups which name the host themselves, including `@admin_hosts` and `@submit_hosts`: an
 * AUTO_ADD_HOSTS rule can name them, and an entry left behind would give its rights to whichever host gets the name
 * next (CS-3744). Left out are:
 * - `@exec_hosts`: it mirrors the execution host list and nobody may write it. The caller rebuilds it once the host
 *   is deleted.
 * - `@admin_hosts`, but only for the host the master daemon runs on: that host has to stay a member, and trying to
 *   take it out would be refused and keep the execution host from being removed.
 * - the host groups of the cluster queues: a queue whose host list names the host is configuration of an
 *   administrator, and it blocks the removal like it blocks "qconf -de".
 *
 * @param hostname name of the host to take out
 * @return the names of the host groups, as the host groups store them
 */
static std::vector<std::string>
ocs_host_get_removable_hgroups(const char *hostname) {
   DENTER(TOP_LAYER);

   const bool is_qmaster_host = sge_hostcmp(hostname, component_get_qualified_hostname()) == 0;
   std::vector<std::string> hgroup_names;

   for (const auto hgroup : ocs::DataStore::master_list<SGE_TYPE_HGROUP>()) {
      const char *hgroup_name = hgroup.get<HGRP_name>();

      if (hgroup_is_system_maintained(hgroup_name) || hgroup_is_queue_group(hgroup_name)) {
         continue;
      }
      if (is_qmaster_host && sge_hostcmp(hgroup_name, ADMIN_HOSTGROUP) == 0) {
         continue;
      }
      if (hgroup.get<HGRP_host_list>().find_first<HR_name>(ocs::tom::Host(hostname)) != nullptr) {
         hgroup_names.emplace_back(hgroup_name);
      }
   }

   DRETURN(hgroup_names);
}

/** @brief Takes a host out of host groups
 *
 * The host group itself is kept even when it becomes empty: an administrator may have built
 * cluster queues on it, and those would lose their configuration with it.
 *
 * There is no rollback. host_is_referenced() has been asked before, but a change can still be refused, for example
 * because an advance reservation needs the host. The host groups changed until then stay changed.
 *
 * @param packet the GDI packet of the request
 * @param task the GDI task of the request
 * @param hostname name of the host to take out
 * @param hgroup_names names of the host groups, see ocs_host_get_removable_hgroups()
 * @param monitor for monitoring qmaster threads
 * @return true if the host is in none of these host groups any more, false if one of them could not be changed
 */
static bool
host_remove_from_hgroups(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname,
                         const std::vector<std::string> &hgroup_names, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   bool ret = true;

   // the list itself is re-read from the data store on every pass, because modifying a host group replaces the
   // element and may even replace the list
   for (const std::string &hgroup_name : hgroup_names) {
      const ocs::tom::ConstElement<ocs::tom::HGRP> old_hgroup =
              ocs::DataStore::master_list<SGE_TYPE_HGROUP>().find_first<HGRP_name>(ocs::tom::Host(hgroup_name.c_str()));
      if (old_hgroup == nullptr) {
         continue;
      }

      // the new host list is the old one without this host
      auto href_list = old_hgroup.get<HGRP_host_list>().clone();
      const ocs::tom::Element<ocs::tom::HR> href = href_list.get().find_first<HR_name>(ocs::tom::Host(hostname));
      if (href) {
         href_list.get().erase(href);
      }

      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      auto hgroup = hgroup_create(&answer_list, hgroup_name.c_str(), std::move(href_list), true);
      if (hgroup == nullptr) {
         ret = false;
      } else {
         gdi_object_t *object = get_gdi_object(ocs::gdi::Target::HGRP_LIST);

         if (ocs_gdi_add_mod<ocs::tom::HGRP>(packet, task, &answer_list, *hgroup, 0, object,
                                             component_get_username(), component_get_qualified_hostname(),
                                             ocs::gdi::Command::NONE, ocs::gdi::SubCommand::NONE,
                                             nullptr, monitor) != STATUS_OK) {
            ret = false;
         }
      }
      answer_list_output(&answer_list);
   }

   DRETURN(ret);
}

/** @brief Whether jobs are running on an execution host
 *
 * @param hostname name of the execution host
 * @return true if at least one slot of one of its queue instances is in use
 */
static bool
host_has_running_jobs(const char *hostname) {
   DENTER(TOP_LAYER);

   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();

   for (const auto cqueue : master_cqueue_list) {
      const ocs::tom::ConstElement<ocs::tom::QU> qinstance =
              cqueue.find_first_in<CQ_qinstances, QU_qhostname>(hostname);

      if (qinstance != nullptr && qinstance_slots_used(qinstance) > 0) {
         DRETURN(true);
      }
   }

   DRETURN(false);
}

/** @brief Remove execution hosts that added themselves and went silent
 *
 * A host which added itself through one of the qmaster_params AUTO_ADD_HOSTS rules carries the
 * time of its registration in EH_auto_added_time. When the qmaster_params AUTO_REMOVE_HOSTS_AFTER
 * names a time and such a host has been unknown for that long, it is taken out of its host groups
 * and deleted from the execution host list, which removes its queue instances with it. This is
 * what keeps a cloud node which disappeared without a shutdown from showing up in qhost and qstat
 * forever.
 *
 * A host which an administrator added is never removed, however long it has been unreachable, and
 * a host which still has jobs running is kept until they are gone. A host which cannot be deleted,
 * because it is still referenced somewhere, keeps its host groups but loses its marker, so that the
 * attempt is not repeated on every tick - the same way the cleanup of the automatically created
 * users gives up.
 *
 * EH_lt_heard_from is not a rolling timestamp: it holds the time at which a host became known and
 * is set back to 0 once the master daemon declares the host unknown, which happens after
 * max_unheard. It therefore says whether a host is alive but not for how long it has been gone,
 * so the moment a host is first seen unknown is remembered here. That also gives the behaviour a
 * restart of the master daemon needs: the memory starts out empty, so the time is measured from
 * the first run of this handler rather than from a last contact nobody recorded.
 *
 * All hosts removed in one run share one local GDI task, as the hosts of one "qconf -de" request do.
 * sge_del_host() only marks that task, and `@exec_hosts` - with the queue instances of every cluster
 * queue that references it - is rebuilt once at the end, still under the global write lock
 * (CS-3606). Without that step the removed host stayed in `@exec_hosts`, and a cluster queue on it
 * kept a queue instance in state "au" for a host that no longer exists.
 *
 * Every run while the removal is switched on ends with one info line in the messages file, naming
 * how many hosts which added themselves were checked and how many of them were removed. It shows
 * that the check is alive even when it removes nothing, and it lets a test wait for the runs
 * instead of guessing when they happen. A run with the removal switched off logs nothing: that is
 * the default, and a line every minute in every cluster that does not use the feature is noise.
 *
 * @param anEvent the timed event that fired
 * @param monitor for monitoring qmaster threads
 *
 * @return nothing
 */
void
sge_automatic_host_cleanup_handler(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // when each host was first seen unknown, by host name. Only this handler touches it, and it
   // runs in the timer thread alone
   static std::map<std::string, uint64_t> unknown_since;

   uint32_t remove_after = mconf_get_auto_remove_hosts_after();
   if (remove_after == 0) {
      // nothing is removed, and what we remembered is of no use when it is switched on again
      unknown_since.clear();
      DRETURN_VOID;
   }

   uint64_t now = sge_get_gmt64();
   uint64_t limit = sge_gmt32_to_gmt64(remove_after);

   // one local request for every host removed in this run, see the function description
   ocs::gdi::Packet packet;
   ocs::gdi::Task task;
   packet.gdi_session = ocs::SessionManager::GDI_SESSION_NONE;

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_WRITE, monitor);
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();

   // for the line that closes the run
   uint32_t checked = 0;
   uint32_t removed_count = 0;

   // not a range-for: hosts are deleted from the list we walk
   ocs::tom::Element<ocs::tom::EH> next = master_ehost_list.front();
   while (next != nullptr) {
      const ocs::tom::Element<ocs::tom::EH> hep = next;
      next = hep.next();

      // a copy: sge_del_host() frees hep, and the name is still needed afterwards
      const std::string hostname_str = hep.get<EH_name>().c_str();
      const char *hostname = hostname_str.c_str();

      // a host which an administrator added carries no time and is never removed
      if (hep.get<EH_auto_added_time>() == 0) {
         unknown_since.erase(hostname);
         continue;
      }
      ++checked;

      // a host we have heard from is alive, whenever that was
      if (hep.get<EH_lt_heard_from>() != 0) {
         unknown_since.erase(hostname);
         continue;
      }

      auto it = unknown_since.find(hostname);
      if (it == unknown_since.end()) {
         DPRINTF("host " SFQ " is unknown, starting to count\n", hostname);
         unknown_since[hostname] = now;
         continue;
      }
      if (now < it->second + limit) {
         continue;
      }

      if (host_has_running_jobs(hostname)) {
         INFO(MSG_AUTOREMOVEHOSTS_BUSY_S, hostname);
         continue;
      }

      uint64_t unknown_for = now - it->second;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      bool removed = false;
      // checked before the first host group changes, so that a host which cannot be deleted keeps its memberships
      const std::vector<std::string> hgroup_names = ocs_host_get_removable_hgroups(hostname);
      if (!host_is_referenced(hep, &answer_list, ocs::DataStore::master_list<SGE_TYPE_CQUEUE>(),
                              ocs::DataStore::master_list<SGE_TYPE_HGROUP>(), &hgroup_names) &&
          host_remove_from_hgroups(&packet, &task, hostname, hgroup_names, monitor)) {
         char ruser[] = "qmaster";
         std::string rhost(component_get_qualified_hostname());

         const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
         removed = sge_del_host(&packet, &task, hep, &answer_list, ruser, rhost.data(),
                                ocs::gdi::Target::EH_LIST, master_hgroup_list,
                                monitor) == STATUS_OK;
      }
      answer_list_output(&answer_list);

      if (removed) {
         INFO(MSG_AUTOREMOVEHOSTS_REMOVED_SU, hostname,
              static_cast<uint32_t>(sge_gmt64_to_gmt32(unknown_for)));
         unknown_since.erase(hostname);
         ++removed_count;
      } else {
         // do not try again on every tick, treat the host as one an administrator added
         ERROR(MSG_AUTOREMOVEHOSTS_FAILED_S, hostname);
         hep.set<EH_auto_added_time>(0);
         unknown_since.erase(hostname);
      }
   }

   // the removed hosts leave @exec_hosts, and their queue instances go with them
   ocs_host_sync_exec_hostgroup_of_task(&packet, &task, monitor);
   global_lock.unlock();

   INFO(MSG_AUTOREMOVEHOSTS_RUN_UU, checked, removed_count);

   DRETURN_VOID;
}

/****
 **** sge_execd_startedup
 ****
 **** gdi call for old request starting_up.
 ****/
/** @brief Register an execution daemon that has just started
 *
 * A restart is not the same as a first start: on a restart the jobs qmaster
 * believes are running there have to be reconciled with what the daemon
 * actually found, which is what @p is_restart selects.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param host the execution host
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @param target which host list the host belongs to
 * @param monitor for monitoring qmaster threads
 * @param is_restart whether the daemon is re-registering
 * @return STATUS_OK on success
 */
int
sge_execd_startedup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::ConstElement<ocs::tom::EH> host,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost, const ocs::gdi::Target target,
                    monitoring_t *monitor, const bool is_restart) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::EH> hep;
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();

   if (!host || !ruser || !rhost) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   bool host_was_added = false;
   // host_list_locate() has a raw form only; the list holds execution hosts
   hep = ocs::tom::Element<ocs::tom::EH>(host_list_locate(master_ehost_list, rhost));
   if (!hep) {
      if (sge_add_host_of_type(packet, task, rhost, ocs::gdi::Target::EH_LIST, monitor) < 0) {
         ERROR_ANSWER(alpp, STATUS_DENIED, MSG_OBJ_INVALIDHOST_S, rhost);
         DRETURN(STATUS_DENIED);
      }

      hep = ocs::tom::Element<ocs::tom::EH>(host_list_locate(master_ehost_list, rhost));
      if (!hep) {
         ERROR_ANSWER(alpp, STATUS_DENIED, MSG_OBJ_NOADDHOST_S, rhost);
         DRETURN(STATUS_DENIED);
      }
      host_was_added = true;
   }

   hep.set<EH_report_seqno>(0);

   // a host which was not known before and which matches one of the rules of the qmaster_params
   // AUTO_ADD_HOSTS added itself to the cluster - mark it as automatically added and put it into
   // the host group which the matching rule names
   if (host_was_added) {
      std::string hgroup_name;

      if (ocs::AutoAddHosts::match_host(rhost, packet->ip, hgroup_name)) {
         INFO(MSG_AUTOADDHOSTS_HOST_S, rhost);
         host_mark_as_auto_added(hep, packet->gdi_session);

         if (!hgroup_name.empty()) {
            if (host_add_to_hgroup(packet, task, rhost, hgroup_name.c_str(), monitor)) {
               INFO(MSG_AUTOADDHOSTS_HGROUP_SS, rhost, hgroup_name.c_str());
            } else {
               // the host itself is added, rejecting the registration would not help anybody
               ERROR(MSG_AUTOADDHOSTS_HGROUPFAILED_SS, rhost, hgroup_name.c_str());
            }
         }
      }
   }

   /*
    * reinit state of all qinstances at this host according to initial_state
    */
   if (!is_restart) {
      for (const auto cqueue : master_cqueue_list) {
         const ocs::tom::List<ocs::tom::QU> qinstance_list = cqueue.get<CQ_qinstances>();
         const auto qinstance = qinstance_list.find_first<QU_qhostname>(ocs::tom::Host(rhost));

         if (qinstance != nullptr) {
            if (sge_qmaster_qinstance_set_initial_state(qinstance, packet->gdi_session)) {
               ocs::tom::ListPtr<ocs::tom::AN> answer_list;

               qinstance_increase_qversion(qinstance);
               sge_event_spool(&answer_list, 0, sgeE_QINSTANCE_MOD, 0, 0, qinstance.get<QU_qname>(),
                               rhost, nullptr, qinstance, nullptr, nullptr, true, true, packet->gdi_session);
               answer_list_output(&answer_list);
            }
         }
      }
   }

   DPRINTF("=====>STARTING_UP: %s %s on >%s< is starting up\n",
           ocs_feature_product_name(FS_SHORT_VERSION).c_str(), "execd", rhost);

   INFO_ANSWER(alpp, STATUS_OK, MSG_LOG_REGISTER_SS, "execd", rhost);

   DRETURN(STATUS_OK);
}



/** @brief Check that every load scaling of a host names a known complex attribute
 *
 * @param answer_list receives messages for the caller
 * @param host the execution host
 * @return STATUS_OK, or STATUS_EUNKNOWN for an unknown attribute
 */
static int
verify_scaling_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ConstElement<ocs::tom::EH> host) {
   DENTER(TOP_LAYER);
   bool ret = true;
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();

   for (const auto hs_elem : host.get<EH_scaling_list>()) {
      const char *name = hs_elem.get<HS_name>();
      const ocs::tom::ConstElement<ocs::tom::CE> centry = centry_list_locate(master_centry_list, name);

      if (centry == nullptr) {
         ERROR_ANSWER(answer_list, STATUS_EUNKNOWN, MSG_OBJ_NOSCALING4HOST_SS, name, host.get<EH_name>().c_str());
         ret = false;
         break;
      }
   }
   DRETURN(ret ? STATUS_OK : STATUS_EUNKNOWN);
}

/**
 * @brief Collect the references of two reference lists of an exec host
 *
 * Every key found in @p Snm1 or @p Snm2 is added once; the list is created,
 * named "", with the first key.
 *
 * @tparam Snm1 the first exec host reference list field, e.g. EH_prj
 * @tparam Snm2 the second exec host reference list field, e.g. EH_xprj
 * @tparam KeyF the key field of a reference, e.g. PR_name
 * @param host the exec host
 * @param refs the references collected so far, extended in place
 */
template <auto Snm1, auto Snm2, auto KeyF>
static void
ocs_host_collect_refs(const ocs::tom::ConstElement<ocs::tom::EH> host,
                      ocs::tom::ListPtr<typename ocs::tom::FieldTraits<KeyF>::Type> &refs) {
   DENTER(TOP_LAYER);
   for (const auto ref_list : {host.get<Snm1>(), host.get<Snm2>()}) {
      for (const auto ep : ref_list) {
         const char *p = ep.template get<KeyF>();
         // a reference without a name was not added, as lAddElemStr() refused a null key
         if (p == nullptr) {
            continue;
         }
         if (!refs) {
            refs = ocs::tom::ListPtr<typename ocs::tom::FieldTraits<KeyF>::Type>::create("");
         }
         if (!refs->template find_first<KeyF>(p)) {
            refs->template emplace_back<KeyF>(p);
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Diff exechost sublists
 *
 * Makes a diff userset/project sublists of an exec host. Names in both lists
 * are removed from both; a list that becomes empty then is freed, as
 * lDiffListStr() did.
 *
 * @tparam Snm1 the first exec host reference list field
 * @tparam Snm2 the second exec host reference list field
 * @tparam KeyF the key field of a reference
 * @param new_host New exec host (EH), or an empty handle
 * @param old_host Old exec host (EH), or an empty handle
 * @param new_sublist List of new references, extended; nullptr to collect none
 * @param old_sublist List of old references, extended; nullptr to collect none
 *
 * @note MT-NOTE: host_diff_sublist() is MT safe
 */
template <auto Snm1, auto Snm2, auto KeyF>
static void
host_diff_sublist(const ocs::tom::ConstElement<ocs::tom::EH> new_host,
                  const ocs::tom::ConstElement<ocs::tom::EH> old_host,
                  ocs::tom::ListPtr<typename ocs::tom::FieldTraits<KeyF>::Type> *new_sublist,
                  ocs::tom::ListPtr<typename ocs::tom::FieldTraits<KeyF>::Type> *old_sublist) {
   DENTER(TOP_LAYER);

   /* collect 'old' entries in 'old_sublist' */
   if (old_host && old_sublist) {
      ocs_host_collect_refs<Snm1, Snm2, KeyF>(old_host, *old_sublist);
   }

   /* collect 'new' entries in 'new_sublist' */
   if (new_host && new_sublist) {
      ocs_host_collect_refs<Snm1, Snm2, KeyF>(new_host, *new_sublist);
   }

   if (new_sublist != nullptr && old_sublist != nullptr && *new_sublist && *old_sublist) {
      const std::size_t new_size = (*new_sublist)->size();
      (*new_sublist)->template remove_common<KeyF>(**old_sublist);
      if ((*new_sublist)->size() != new_size) {
         // lDiffListStr() freed a list that a removal emptied
         if ((*new_sublist)->empty()) {
            new_sublist->reset();
         }
         if ((*old_sublist)->empty()) {
            old_sublist->reset();
         }
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Diff old/new exec host projects
 *
 * A diff new/old is made regarding exec host projects/xprojects.
 * Project references are returned in new_prj/old_prj.
 *
 * @param new_host New exec host (EH), or an empty handle
 * @param old_host Old exec host (EH), or an empty handle
 * @param new_prj New project references (PR), extended; nullptr to collect none
 * @param old_prj Old project references (PR), extended; nullptr to collect none
 *
 * @note MT-NOTE: host_diff_projects() is not MT safe
 */
void
host_diff_projects(const ocs::tom::ConstElement<ocs::tom::EH> new_host,
                   const ocs::tom::ConstElement<ocs::tom::EH> old_host,
                   ocs::tom::ListPtr<ocs::tom::PR> *new_prj, ocs::tom::ListPtr<ocs::tom::PR> *old_prj) {
   DENTER(TOP_LAYER);
   host_diff_sublist<EH_prj, EH_xprj, PR_name>(new_host, old_host, new_prj, old_prj);
   DRETURN_VOID;
}

/**
 * @brief Diff old/new exec host usersets
 *
 * A diff new/old is made regarding exec host acl/xacl.
 * Userset references are returned in new_acl/old_acl.
 *
 * @param new_host New exec host (EH), or an empty handle
 * @param old_host Old exec host (EH), or an empty handle
 * @param new_acl New userset references (US), extended; nullptr to collect none
 * @param old_acl Old userset references (US), extended; nullptr to collect none
 *
 * @note MT-NOTE: host_diff_usersets() is not MT safe
 */
void
host_diff_usersets(const ocs::tom::ConstElement<ocs::tom::EH> new_host,
                   const ocs::tom::ConstElement<ocs::tom::EH> old_host,
                   ocs::tom::ListPtr<ocs::tom::US> *new_acl, ocs::tom::ListPtr<ocs::tom::US> *old_acl) {
   DENTER(TOP_LAYER);
   host_diff_sublist<EH_acl, EH_xacl, US_name>(new_host, old_host, new_acl, old_acl);
   DRETURN_VOID;
}


/**
 * @brief Update categories wrts userset/project
 *
 * The userset/project information wrts categories is updated based
 * on new/old exec host configuration and events are sent upon
 * changes.
 *
 * @param new_hep New exec host (EH)
 * @param old_hep Old exec host (EH)
 * @param gdi_session the session the change belongs to
 *
 * @note MT-NOTE: host_update_categories() is not MT safe
 */
static void
host_update_categories(const ocs::tom::ConstElement<ocs::tom::EH> new_hep,
                       const ocs::tom::ConstElement<ocs::tom::EH> old_hep, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   {
      ocs::tom::ListPtr<ocs::tom::PR> new_lp;
      ocs::tom::ListPtr<ocs::tom::PR> old_lp;
      host_diff_projects(new_hep, old_hep, &new_lp, &old_lp);
      project_update_categories(new_lp.get(), old_lp.get(), gdi_session);
   }

   {
      ocs::tom::ListPtr<ocs::tom::US> new_lp;
      ocs::tom::ListPtr<ocs::tom::US> old_lp;
      host_diff_usersets(new_hep, old_hep, &new_lp, &old_lp);
      userset_update_categories(new_lp.get(), old_lp.get(), gdi_session);
   }
   DRETURN_VOID;
}

/**
 * @brief Whether a changed fixed value of a host can make a scheduled job unfit for the host (CS-3712)
 *
 * The relation of the complex entry says which direction is a restriction: the scheduler matches a request
 * `req` against the offered value `off` as `req <relop> off`, so with `<=` and `<` a lower value can refuse a
 * request it granted before, with `>=` and `>` a higher one, and with `==`, `!=` any change.
 *
 * @param def the complex entry the value belongs to
 * @param old_ce the value before the change, filled in
 * @param new_ce the value after the change, filled in
 * @return true when the new value may refuse a request the old one granted
 */
static bool
host_fixed_value_restricted(const ocs::tom::ConstElement<ocs::tom::CE> def,
                            const ocs::tom::ConstElement<ocs::tom::CE> old_ce,
                            const ocs::tom::ConstElement<ocs::tom::CE> new_ce) {
   DENTER(TOP_LAYER);
   using ocs::CEntry;
   const auto type = static_cast<CEntry::Type>(def.get<CE_valtype>());
   const bool numeric = type == CEntry::Type::INT || type == CEntry::Type::TIME || type == CEntry::Type::MEM ||
                        type == CEntry::Type::BOOL || type == CEntry::Type::DOUBLE;
   if (!numeric) {
      // strings and host names are compared for (in)equality only
      const char *old_value = old_ce.get<CE_stringval>();
      const char *new_value = new_ce.get<CE_stringval>();
      DRETURN(sge_strnullcmp(old_value, new_value) != 0);
   }
   const double old_value = old_ce.get<CE_doubleval>();
   const double new_value = new_ce.get<CE_doubleval>();
   switch (def.get<CE_relop>()) {
      case CMPLXLE_OP:
      case CMPLXLT_OP:
         DRETURN(new_value < old_value);
      case CMPLXGE_OP:
      case CMPLXGT_OP:
         DRETURN(new_value > old_value);
      default:
         DRETURN(new_value != old_value);
   }
}

/**
 * @brief Whether a change of a host's complex_values can make a scheduled job unfit for the host (CS-3712)
 *
 * An order the scheduler computed against the old values carries the old version of the queue instances, and
 * qmaster refuses it when the version was raised. That is needed for a fixed value only: a consumable is booked
 * against the current value when the job is delivered, and a job that no longer fits is refused there with the
 * reason (GE-3306); raising the version for it would refuse orders that still fit. A fixed value restricts when
 * it is added (it is then compared where it was not before), removed, or moved against its relation; a change in
 * the other direction, and a list written back unchanged, do not.
 *
 * @param old_list the complex_values before the change, may be an empty handle
 * @param new_list the complex_values after the change, filled in, may be an empty handle
 * @param master_centry_list the complex entries
 * @return true when the queue instances of the host have to get a new version
 */
static bool
host_complex_values_restricted(const ocs::tom::ConstList<ocs::tom::CE> old_list,
                               const ocs::tom::ConstList<ocs::tom::CE> new_list,
                               const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);

   // the old values filled in, so that numbers compare as numbers
   ocs::tom::ListPtr<ocs::tom::CE> old_filled;
   if (old_list) {
      old_filled = old_list.clone("");
      ocs::tom::ListPtr<ocs::tom::AN> ignored;
      static_cast<void>(centry_list_fill_request(*old_filled, &ignored, master_centry_list, true, false, false));
   }

   // whether a value is a fixed value; a name no complex entry has is left to the checks that refuse it
   auto fixed_def = [&master_centry_list](const char *name) {
      ocs::tom::ConstElement<ocs::tom::CE> def;
      if (name != nullptr && master_centry_list) {
         def = master_centry_list.find_first<CE_name>(name);
      }
      if (def && def.get<CE_consumable>() != CONSUMABLE_NO) {
         def = ocs::tom::ConstElement<ocs::tom::CE>();
      }
      return def;
   };

   if (old_filled) {
      for (const auto old_ce : *old_filled) {
         const char *name = old_ce.get<CE_name>();
         const auto def = fixed_def(name);
         if (!def) {
            continue;
         }
         if (old_ce.get<CE_valtype>() == 0) {
            // the old value could not be filled in, so it cannot be compared: assume the worst
            DRETURN(true);
         }
         ocs::tom::ConstElement<ocs::tom::CE> new_ce;
         if (new_list) {
            new_ce = new_list.find_first<CE_name>(name);
         }
         if (!new_ce || host_fixed_value_restricted(def, old_ce, new_ce)) {
            DRETURN(true);
         }
      }
   }
   if (new_list) {
      for (const auto new_ce : new_list) {
         const char *name = new_ce.get<CE_name>();
         if (fixed_def(name) && (!old_filled || !old_filled->find_first<CE_name>(name))) {
            DRETURN(true);
         }
      }
   }
   DRETURN(false);
}

/**
 * @brief Modify the threshold configuration sublist
 *
 * Validation tries to find each element of the ep element in the threshold identified by nm.
 * Elements which already exist here are copied into sublist of new_ep.
 *
 * @param alpp The answer list
 * @param ep The source object element
 * @param new_ep The target object element
 * @param sub_command The add, modify, remove command
 * @param attr_name The attribute name
 * @param object_name The target object name
 * @param changed Set to whether the change can make a scheduled job unfit for the host, so that the queue
 *                instances need a new version, see host_complex_values_restricted(); left alone on an error
 *
 * @return 0 if success, STATUS_EUNKNOWN on an error, which leaves new_ep unchanged
 *
 * @note MT-NOTE: attr_mod_threshold() is MT safe
 */
static int
attr_mod_threshold(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::Element<ocs::tom::EH> ep,
                   const ocs::tom::Element<ocs::tom::EH> new_ep, const ocs::gdi::SubCommand sub_command,
                   const char *attr_name, const char *object_name, bool *changed) {
   DENTER(TOP_LAYER);

   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
   const auto master_ar_list = ocs::DataStore::master_list<SGE_TYPE_AR>();
   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();

   /* ---- attribute EH_consumable_config_list */
   if (ep.has<EH_consumable_config_list>()) {
      DPRINTF("got new %s\n", attr_name);

      // reject duplicate entries
      if (ocs::CEntry::has_duplicates(ep.get<EH_consumable_config_list>(), alpp, "complex_values")) {
         DRETURN(STATUS_EUNKNOWN);
      }

      /* check if corresponding complex attributes exist */
      if (ensure_attrib_available(alpp, ep.get<EH_consumable_config_list>(), master_centry_list)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      /* work on a temporary element to allow rollback on error */
      auto tmp_elem = new_ep.clone();

      const ocs::tom::SublistOutcome outcome =
         attr_mod_sub_list<EH_consumable_config_list, CE_name>(alpp, *tmp_elem, ep, sub_command, attr_name,
                                                              object_name);
      if (!outcome.ok) {
         DRETURN(STATUS_EUNKNOWN);
      }

      // ensure that slots-attribute is part of the list
      if (host_ensure_slots_are_defined(*tmp_elem, new_ep.get<EH_processors>())) {
         DRETURN(STATUS_EUNKNOWN);
      }

      // fill missing attributes in EH_consumable_config_list
      if (centry_list_fill_request(tmp_elem->get<EH_consumable_config_list>(), alpp, master_centry_list, true,
                                   false, false)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      // a value list written back unchanged, or a consumable changed, keeps the queue versions (CS-3712)
      const bool restricted = outcome.changed &&
                              host_complex_values_restricted(new_ep.get<EH_consumable_config_list>(),
                                                             tmp_elem->get<EH_consumable_config_list>(),
                                                             master_centry_list);

      // an RSMAP written as a bare amount gets the ids 0 to amount-1 here - has to happen before
      // the resources are debited below, which books the utilization per id
      if (!centry_list_rsmap_expand_implicit_ids(alpp,
                                                 tmp_elem->get<EH_consumable_config_list>())) {
         DRETURN(STATUS_EUNKNOWN);
      }

      // debit resources
      {
         const char *host = tmp_elem->get<EH_name>();
         int global_host = !strcmp(SGE_GLOBAL_NAME, host);

         // initialize booking
         tmp_elem->set<EH_resource_utilization>(nullptr);
         debit_host_consumable(ocs::tom::ConstElement<ocs::tom::JB>(), ocs::tom::ConstElement<ocs::tom::JAT>(),
                               ocs::tom::ConstList<ocs::tom::GRU>(), ocs::tom::ConstElement<ocs::tom::PE>(),
                               *tmp_elem, master_centry_list, 0, true, true, nullptr);

         // do the resource booking
         for (const auto jep : master_job_list) {
            for (const ocs::tom::ConstElement<ocs::tom::JAT> jatep : jep.get<JB_ja_tasks>()) {
               ocs::tom::ConstList<ocs::tom::JG> gdil = jatep.get<JAT_granted_destin_identifier_list>();
               int slots;
               bool is_master_task = false;
               const ocs::tom::ConstElement<ocs::tom::PE> pe = jatep.get<JAT_pe_object>();
               ocs::tom::ConstList<ocs::tom::GRU> granted_resources_list = jatep.get<JAT_granted_resources_list>();

               if (global_host || (gdil.front() == gdil.find_first<JG_qhostname>(ocs::tom::Host(host)))) {
                  is_master_task = true;
               }

               slots = nslots_granted(gdil, global_host ? nullptr : host);

               if (slots > 0) {
                  // do_per_host_booking is true, we book on one host once
                  debit_host_consumable(jep, jatep, granted_resources_list, pe, *tmp_elem, master_centry_list, slots,
                                        is_master_task, true, nullptr);
               }
            }
         }

         for (const auto ar_ep : master_ar_list) {
            ocs::tom::ConstList<ocs::tom::JG> gdil = ar_ep.get<AR_granted_slots>();
            const ocs::tom::ConstElement<ocs::tom::JG> gdil_ep = gdil.find_first<JG_qhostname>(ocs::tom::Host(host));

            // in case the master task is running on this host, need to book per JOB consumables
            bool is_master_task = false;
            if (gdil_ep == gdil.front()) {
               is_master_task = true;
            }

            // we book per host consumables once
            bool do_per_host_booking = true;

            const char *pe_name = ar_ep.get<AR_granted_pe>();
            ocs::tom::ConstElement<ocs::tom::PE> pe = nullptr;
            if (pe_name != nullptr) {
               pe = master_pe_list.find_first<PE_name>(pe_name);
            }

            if (gdil_ep != nullptr) {
               auto dummy_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
               job_set_hard_resource_list(*dummy_job, ar_ep.get<AR_resource_list>().clone());

               for (const auto host_gdil_ep : gdil.find_all<JG_qhostname>(ocs::tom::Host(host))) {
                  rc_add_job_utilization(host_gdil_ep, *dummy_job, pe, 0,
                                         SCHEDULING_RECORD_ENTRY_TYPE_RESERVING,
                                         *tmp_elem, master_centry_list,
                                         host_gdil_ep.get<JG_slots>(), host, ar_ep.get<AR_start_time>(),
                                         ar_ep.get<AR_duration>(), HOST_TAG, false, is_master_task,
                                         do_per_host_booking, ar_ep.get<AR_granted_resources_list>());
                  is_master_task = false;
                  do_per_host_booking = false;
               }
            }
         }
      }

      if (ar_list_has_reservation_due_to_host_complex_attr(master_ar_list, alpp,
                                                           *tmp_elem, master_centry_list)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      /* copy back the consumable config and resource utilization lists to new exec host object */
      {
         auto t = tmp_elem->exchange<EH_consumable_config_list>(ocs::tom::ListPtr<ocs::tom::CE>());
         t = new_ep.exchange<EH_consumable_config_list>(std::move(t));
         static_cast<void>(tmp_elem->exchange<EH_consumable_config_list>(std::move(t)));

         auto u = tmp_elem->exchange<EH_resource_utilization>(ocs::tom::ListPtr<ocs::tom::RUE>());
         u = new_ep.exchange<EH_resource_utilization>(std::move(u));
         static_cast<void>(tmp_elem->exchange<EH_resource_utilization>(std::move(u)));
      }

      // only now new_ep holds the change; an error above left it as it was
      *changed = restricted;
   }

   DRETURN(0);
}





