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
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "uti/sge_bitfield.h"
#include "uti/sge_hostname.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_AutoAddHosts.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/ocs_TopologyString.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_id.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_hgroup.h"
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

#include "comm/commlib.h"
#include "comm/cl_communication.h"

#include "sched/sge_job_schedd.h"
#include "sched/sge_resource_utilization.h"
#include "sched/sge_serf.h"
#include "sched/debit.h"
#include "sched/valid_queue_user.h"

#include "spool/sge_spooling.h"

#include "ocs_ReportingFileWriter.h"
#include "symbols.h"
#include "msg_common.h"
#include "msg_qmaster.h"
#include "sge_host_qmaster.h"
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
exec_host_change_queue_version(const char *exechost_name, u_long64 gdi_session);

static void
master_kill_execds(ocs::gdi::Packet *packet, ocs::gdi::Task *task);

static void
host_trash_nonstatic_load_values(lListElem *host);

static void
notify(lListElem *lel, ocs::gdi::Packet *packet, ocs::gdi::Task *task,
       int kill_jobs, int force);

static int
verify_scaling_list(lList **alpp, lListElem *host);

static void
host_update_categories(const lListElem *new_hep, const lListElem *old_hep, u_long64 gdi_session);

static int
attr_mod_threshold(lList **alpp, lListElem *ep, lListElem *new_ep, ocs::gdi::Command::Cmd cmd,
                   ocs::gdi::SubCommand::SubCmd sub_command, const char *attr_name, const char *object_name,
                   bool *changed);

void
host_initalitze_timer() {
   DENTER(TOP_LAYER);
   const lList *master_ehost_list = *ocs::DataStore::get_master_list(SGE_TYPE_EXECHOST);

   /* initiate timer for all hosts because they start in 'unknown' state */
   if (master_ehost_list) {
      lListElem *host = nullptr;
      lListElem *global_host_elem = nullptr;
      lListElem *template_host_elem = nullptr;

      /* get "global" element pointer */
      global_host_elem = host_list_locate(master_ehost_list, SGE_GLOBAL_NAME);

      /* get "template" element pointer */
      template_host_elem = host_list_locate(master_ehost_list, SGE_TEMPLATE_NAME);

      for_each_rw(host, master_ehost_list) {
         if ((host != global_host_elem) && (host != template_host_elem)) {
            reschedule_add_additional_time(sge_gmt32_to_gmt64(load_report_interval(host)));
            reschedule_unknown_trigger(host);
            reschedule_add_additional_time(0);
         }
      }
   }
   DRETURN_VOID;
}


/****** qmaster/host/host_trash_nonstatic_load_values() ***********************
*  NAME
*     host_trash_nonstatic_load_values() -- Trash old load values 
*
*  SYNOPSIS
*     static void host_trash_nonstatic_load_values(lListElem *host) 
*
*  FUNCTION
*     Trash old load values in "host" element 
*
*  INPUTS
*     lListElem *host - EH_Type element 
*
*  RESULT
*     void - None
*******************************************************************************/
static void
host_trash_nonstatic_load_values(lListElem *host) {
   lListElem *load_attr;

   lList *load_attr_list = lGetListRW(host, EH_load_list);
   lListElem *next_load_attr = lFirstRW(load_attr_list);
   while ((load_attr = next_load_attr)) {
      next_load_attr = lNextRW(load_attr);
      if (!lGetBool(load_attr, HL_is_static)) {
         lRemoveElem(load_attr_list, &load_attr);
      }
   }
}

/* ------------------------------------------ 

   adds the host to host_list with type 

   -1 error 
   0 ok
   1 host does exist

 */
int
sge_add_host_of_type(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname, u_long32 target, monitoring_t *monitor) {
   int ret;
   int dataType;
   int pos;
   lListElem *ep;
   gdi_object_t *object;
   lList *ppList = nullptr;
   const char *username = component_get_username();
   const char *qualified_hostname = component_get_qualified_hostname();

   DENTER(TOP_LAYER);

   if (hostname == nullptr) {
      DRETURN(-1);
   }

   object = get_gdi_object(target);

   /* prepare template */
   ep = lCreateElem(object->type);
   pos = lGetPosInDescr(object->type, object->key_nm);
   dataType = lGetPosType(object->type, pos);
   switch (dataType) {
      case lStringT:
         lSetString(ep, object->key_nm, hostname);
         break;
      case lHostT:
         lSetHost(ep, object->key_nm, hostname);
         break;
      default:
      DPRINTF("sge_add_host_of_type: unexpected datatype\n");
   }
   ret = sge_gdi_add_mod_generic(packet, task, nullptr, ep, 1, object, username,
                                 qualified_hostname, ocs::gdi::Command::SGE_GDI_NONE,
                                 ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &ppList, monitor);
   lFreeElem(&ep);
   lFreeList(&ppList);

   DRETURN((ret == STATUS_OK) ? 0 : -1);
}

bool
host_list_add_missing_href(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const lList *this_list, lList **answer_list,
                           const lList *href_list, monitoring_t *monitor) {
   bool ret = true;
   const lListElem *href = nullptr;

   DENTER(TOP_LAYER);
   for_each_ep(href, href_list) {
      const char *hostname = lGetHost(href, HR_name);
      lListElem *host = host_list_locate(this_list, hostname);

      if (host == nullptr) {
         ret &= (sge_add_host_of_type(packet, task, hostname, ocs::gdi::Target::TargetValue::SGE_EH_LIST, monitor) == 0);
      }
   }
   DRETURN(ret);
}

/**
 * @brief Delete a host from an execution, administrative or submit host list
 *
 * The host list is spooled to disk. A name that cannot be resolved is looked up as it was given; a name of
 * `CL_MAXHOSTNAMELEN` characters or more is refused, because no host can have it (CS-3214).
 *
 * @param packet the GDI packet of the request
 * @param task the GDI task of the request
 * @param hep the host to delete; only its name is used
 * @param[out] alpp receives the result messages
 * @param ruser the user who requested the deletion
 * @param rhost the host the request came from
 * @param target the host list the host belongs to (`SGE_EH_LIST`, `SGE_AH_LIST` or `SGE_SH_LIST`)
 * @param master_hgroup_list the host groups, to check that the host is not referenced
 * @return `STATUS_OK` on success, `STATUS_ESYNTAX` for an over-long name, `STATUS_EEXIST` if the host does not
 *         exist, otherwise another `STATUS_*` error code
 */
int sge_del_host(ocs::gdi::Packet *packet, ocs::gdi::Task *task, lListElem *hep, lList **alpp, char *ruser, char *rhost, u_long32 target,
                 const lList *master_hgroup_list) {
   int pos;
   lListElem *ep;
   const char *host;
   char unique[CL_MAXHOSTNAMELEN];
   lList **host_list = nullptr;
   int nm = 0;
   const char *name = nullptr;
   int ret;
   const char *qualified_hostname = component_get_qualified_hostname();
   lList **master_ehost_list = ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);
   lList **master_ahost_list = ocs::DataStore::get_master_list_rw(SGE_TYPE_ADMINHOST);
   lList **master_shost_list = ocs::DataStore::get_master_list_rw(SGE_TYPE_SUBMITHOST);
   const lList *master_cqueue_list = *ocs::DataStore::get_master_list(SGE_TYPE_CQUEUE);

   DENTER(TOP_LAYER);

   if (!hep || !ruser || !rhost) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   switch (target) {
      case ocs::gdi::Target::TargetValue::SGE_EH_LIST:
         host_list = master_ehost_list;
         nm = EH_name;
         name = "execution host";
         break;
      case ocs::gdi::Target::TargetValue::SGE_AH_LIST:
         host_list = master_ahost_list;
         nm = AH_name;
         name = "administrative host";
         break;
      case ocs::gdi::Target::SGE_SH_LIST:
         host_list = master_shost_list;
         nm = SH_name;
         name = "submit host";
         break;
      default:
      DRETURN(STATUS_EUNKNOWN);
   }
   /* ep is no host element, if ep has no nm */
   if ((pos = lGetPosViaElem(hep, nm, SGE_NO_ABORT)) < 0) {
      ERROR(MSG_SGETEXT_MISSINGCULLFIELD_SS, lNm2Str(nm), __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   host = lGetPosHost(hep, pos);
   if (!host) {
      ERROR(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   ret = sge_resolve_hostname(host, unique, EH_name);
   if (ret == CL_RETVAL_HOSTNAME_LENGTH_ERROR && unique[0] == '\0') {
      // CS-3214: no host has a name this long - never look one up by a shortened name
      ERROR(MSG_HOSTNAME_TOO_LONG_D, CL_MAXHOSTNAMELEN - 1);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_ESYNTAX);
   }
   // any other error: the name is used as it was given, due to CR 6319231, IZ 1760

   /* check if host is in host list */
   if ((ep = host_list_locate(*host_list, unique)) == nullptr) {
      /* may be host was not the unique hostname.
         Get the unique hostname and try to find it again. */
      if (getuniquehostname(host, unique, 0) != CL_RETVAL_OK) {
         ERROR(MSG_SGETEXT_CANTRESOLVEHOST_S, host);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      /* again check if host is in host list. This time use the unique
         hostname */
      if ((ep = host_list_locate(*host_list, unique)) == nullptr) {
         ERROR(MSG_SGETEXT_DOESNOTEXIST_SS, name, host);
         answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EEXIST);
      }
   }

   /* 
      check if someone tries to delete 
      the qmaster host from admin host list
   */
   if (target == ocs::gdi::Target::SGE_AH_LIST &&
       !sge_hostcmp(unique, qualified_hostname)) {
      ERROR(MSG_SGETEXT_CANTDELADMINQMASTER_S, qualified_hostname);
      answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EEXIST);
   }

   if (target == ocs::gdi::Target::SGE_EH_LIST &&
       host_is_referenced(hep, alpp, master_cqueue_list, master_hgroup_list)) {
      answer_list_log(alpp, false, true);
      DRETURN(STATUS_ESEMANTIC);
   }

   if (target == ocs::gdi::Target::SGE_EH_LIST && !strcasecmp(unique, "global")) {
      ERROR(SFNMAX, MSG_OBJ_DELGLOBALHOST);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_ESEMANTIC);
   }

   /* remove host file and send event */
   switch (target) {
      case ocs::gdi::Target::SGE_AH_LIST: {
         lList *answer_list = nullptr;
         sge_event_spool(&answer_list, 0, sgeE_ADMINHOST_DEL,
                         0, 0, lGetHost(ep, nm), nullptr, nullptr,
                         nullptr, nullptr, nullptr, true, true, packet->gdi_session);
         answer_list_output(&answer_list);
      }
         break;
      case ocs::gdi::Target::SGE_EH_LIST: {
         // a deleted host does not report, rescheduled jobs must not wait for their old runs
         reschedule_clear_deferred_starts_of_host(ep, packet->gdi_session);

         lList *answer_list = nullptr;
         sge_event_spool(&answer_list, 0, sgeE_EXECHOST_DEL,
                         0, 0, lGetHost(ep, nm), nullptr, nullptr,
                         nullptr, nullptr, nullptr, true, true, packet->gdi_session);
         answer_list_output(&answer_list);
      }
         host_update_categories(nullptr, ep, packet->gdi_session);

         break;
      case ocs::gdi::Target::SGE_SH_LIST: {
         lList *answer_list = nullptr;
         sge_event_spool(&answer_list, 0, sgeE_SUBMITHOST_DEL,
                         0, 0, lGetHost(ep, nm), nullptr, nullptr,
                         nullptr, nullptr, nullptr, true, true, packet->gdi_session);
         answer_list_output(&answer_list);
      }
         break;
   }

   /* delete found host element */
   lRemoveElem(*host_list, &ep);

   INFO(MSG_SGETEXT_REMOVEDFROMLIST_SSSS, ruser, rhost, unique, name);
   answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);

   // CS-3272: a new host may take over the address at once, e.g. in a cloud
   if (target == ocs::gdi::Target::SGE_EH_LIST) {
      int forgotten = 0;
      if (cl_com_host_list_forget_host(unique, &forgotten) == CL_RETVAL_OK && forgotten > 0) {
         INFO(MSG_HOST_FORGOTTENINHOSTCACHE_IS, forgotten, unique);
      }
   }
   DRETURN(STATUS_OK);
}

/* ------------------------------------------------------------ */

/** @brief Apply one attribute change to a host
 *
 * The gdi_object_t::modifier for hosts; see sge_c_gdi.h for the sequence it
 * is called from. On add, a host name that is unsafe as a spool path
 * component is rejected (CS-2364).
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param new_host the host as it is to become
 * @param ep the reduced element the client sent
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
host_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, lList **alpp, lListElem *new_host, lListElem *ep, int add,
         const char *ruser, const char *rhost, gdi_object_t *object,
         ocs::gdi::Command::Cmd cmd, ocs::gdi::SubCommand::SubCmd sub_command, monitoring_t *monitor) {
   const char *host;
   int nm;
   int pos;
   int dataType;
   bool changed = false;
   bool update_qversion = false;
   const lList *master_project_list = *ocs::DataStore::get_master_list(SGE_TYPE_PROJECT);
   const lList *master_userset_list = *ocs::DataStore::get_master_list(SGE_TYPE_USERSET);
   const lList *master_centry_list = *ocs::DataStore::get_master_list(SGE_TYPE_CENTRY);
   const lList *master_ar_list = *ocs::DataStore::get_master_list(SGE_TYPE_AR);

   DENTER(TOP_LAYER);

   nm = object->key_nm;

   /* ---- [EAS]H_name */
   if (add) {
      if (attr_mod_str(alpp, ep, new_host, nm, object->object_name)) {
         goto ERROR;
      }
   }
   pos = lGetPosViaElem(new_host, nm, SGE_NO_ABORT);
   dataType = lGetPosType(lGetElemDescr(new_host), pos);
   if (dataType == lHostT) {
      host = lGetHost(new_host, nm);
   } else {
      host = lGetString(new_host, nm);
   }

   /* On add, reject a host name that is unsafe as a spool path component (e.g.
    * "../../tmp/x"): host names skip verify_str_key() and are used verbatim as a
    * spool-file key, so validate at the input boundary too (CS-2364, CWE-22).
    * The flatfile spool layer has a matching defence-in-depth guard. */
   if (add && !verify_host_name(alpp, host)) {
      goto ERROR;
   }

   if (nm == EH_name) {
      bool acl_changed = false;

      /* ---- EH_scaling_list */
      if (lGetPosViaElem(ep, EH_scaling_list, SGE_NO_ABORT) >= 0) {
         if (!attr_mod_sub_list(alpp, new_host, EH_scaling_list, HS_name, ep, cmd,
                                sub_command, SGE_ATTR_LOAD_SCALING, SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (verify_scaling_list(alpp, new_host) != STATUS_OK) {
            goto ERROR;
         }
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_consumable_config_list */
      if (lGetPosViaElem(ep, EH_consumable_config_list, SGE_NO_ABORT) >= 0) {
         // only a change that can make a scheduled job unfit raises the queue versions (CS-3712, GE-3306)
         bool complex_values_restricted = false;
         if (attr_mod_threshold(alpp, ep, new_host, cmd, sub_command, SGE_ATTR_COMPLEX_VALUES, SGE_OBJ_EXECHOST,
                                &complex_values_restricted)) {
            goto ERROR;
         }
         if (complex_values_restricted) {
            update_qversion = true;
         }
      }

      /* ---- EH_acl */
      if (lGetPosViaElem(ep, EH_acl, SGE_NO_ABORT) >= 0) {
         DPRINTF("got new EH_acl\n");
         /* check acl list */
         if (userset_list_validate_acl_list(lGetList(ep, EH_acl), alpp, master_userset_list) != STATUS_OK) {
            goto ERROR;
         }
         if (!attr_mod_sub_list(alpp, new_host, EH_acl, US_name, ep, cmd,
                                sub_command, SGE_ATTR_USER_LISTS, SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (changed) {
            acl_changed = true;
            update_qversion = true;
         }
      }

      /* ---- EH_xacl */
      if (lGetPosViaElem(ep, EH_xacl, SGE_NO_ABORT) >= 0) {
         DPRINTF("got new EH_xacl\n");
         /* check xacl list */
         if (userset_list_validate_acl_list(lGetList(ep, EH_xacl), alpp, master_userset_list) != STATUS_OK) {
            goto ERROR;
         }
         if (!attr_mod_sub_list(alpp, new_host, EH_xacl, US_name, ep, cmd,
                                sub_command, SGE_ATTR_XUSER_LISTS,
                                SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (changed) {
            acl_changed = true;
            update_qversion = true;
         }
      }


      /* ---- EH_prj */
      if (lGetPosViaElem(ep, EH_prj, SGE_NO_ABORT) >= 0) {
         DPRINTF("got new EH_prj\n");
         /* check prj list */
         if (verify_project_list(alpp, lGetList(ep, EH_prj), master_project_list, "projects", object->object_name,
                                 host) != STATUS_OK) {
            goto ERROR;
         }
         if (!attr_mod_sub_list(alpp, new_host, EH_prj, PR_name, ep, cmd,
                                sub_command, SGE_ATTR_PROJECTS,
                                SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_xprj */
      if (lGetPosViaElem(ep, EH_xprj, SGE_NO_ABORT) >= 0) {
         DPRINTF("got new EH_xprj\n");
         /* check xprj list */
         if (verify_project_list(alpp, lGetList(ep, EH_xprj), master_project_list, "xprojects", object->object_name,
                                 host) != STATUS_OK) {
            goto ERROR;
         }
         if (!attr_mod_sub_list(alpp, new_host, EH_xprj, PR_name, ep, cmd,
                                sub_command, SGE_ATTR_XPROJECTS,
                                SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (changed) {
            update_qversion = true;
         }
      }

      /* ---- EH_usage_scaling_list */
      if (lGetPosViaElem(ep, EH_usage_scaling_list, SGE_NO_ABORT) >= 0) {
         if (!attr_mod_sub_list(alpp, new_host, EH_usage_scaling_list, HS_name, ep, cmd,
                                sub_command, SGE_ATTR_USAGE_SCALING, SGE_OBJ_EXECHOST, 0, &changed)) {
            goto ERROR;
         }
         if (changed) {
            update_qversion = true;
         }
      }

      if (lGetPosViaElem(ep, EH_report_variables, SGE_NO_ABORT) >= 0) {
         /*
          * Every name the request adds or sets has to be a complex variable. Checked before the merge:
          * attr_mod_sub_list() consumes the request's sub-list, an appended name leaves it for the host's.
          * A remove names what goes, so an unknown name may be removed.
          */
         if (!(sub_command & ocs::gdi::SubCommand::SGE_GDI_REMOVE)) {
            const lListElem *var;

            for_each_ep(var, lGetList(ep, EH_report_variables)) {
               const char *name = lGetString(var, STU_name);
               if (centry_list_locate(master_centry_list, name) == nullptr) {
                  ERROR(MSG_SGETEXT_UNKNOWN_RESOURCE_S, name);
                  answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
                  goto ERROR;
               }
            }
         }

         if (!attr_mod_sub_list(alpp, new_host, EH_report_variables, STU_name, ep, cmd,
                                sub_command, "report_variables",
                                SGE_OBJ_EXECHOST, 0, nullptr)) {
            goto ERROR;
         }
      }

      if (acl_changed) {
         lListElem *ar;

         for_each_rw(ar, master_ar_list) {
            if (lGetElemHost(lGetList(ar, AR_granted_slots), JG_qhostname, host)) {
               if (!sge_ar_have_users_access(nullptr, ar, host, lGetList(new_host, EH_acl),
                                             lGetList(new_host, EH_xacl), master_userset_list)) {
                  ERROR(MSG_PARSE_MOD3_REJECTED_DUE_TO_AR_SU, SGE_ATTR_USER_LISTS, lGetUlong(ar, AR_id));
                  answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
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

int
host_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, lList **alpp, lListElem *ep, gdi_object_t *object) {
   DENTER(TOP_LAYER);

   const char *key;
   int pos = lGetPosViaElem(ep, object->key_nm, SGE_NO_ABORT);
   if (lGetPosType(lGetElemDescr(ep), pos) == lHostT) {
      key = lGetHost(ep, object->key_nm);
   } else {
      key = lGetString(ep, object->key_nm);
   }

   sge_object_type host_type = SGE_TYPE_ADMINHOST;
   switch (object->key_nm) {
      case AH_name:
         host_type = SGE_TYPE_ADMINHOST;
         break;
      case EH_name:
         host_type = SGE_TYPE_EXECHOST;
         break;
      case SH_name:
         host_type = SGE_TYPE_SUBMITHOST;
         break;
   }

   int ret = 0;
   lList *answer_list = nullptr;
   bool dbret = spool_write_object(&answer_list, spool_get_default_context(), ep, key, host_type,
                                   true);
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

int
host_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, lListElem *ep, lListElem *old_ep, gdi_object_t *object, lList **ppList, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   lList *master_ehost_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);

   switch (object->key_nm) {
      case EH_name: {
         const char *host = lGetHost(ep, EH_name);
         int global_host = !strcmp(SGE_GLOBAL_NAME, host);

         if (global_host) {
            host_list_merge(master_ehost_list);
         } else {
            const lListElem *global_ep = lGetElemHost(master_ehost_list, EH_name, SGE_GLOBAL_NAME);
            host_merge(ep, global_ep);
         }

         host_update_categories(ep, old_ep, packet->gdi_session);
         sge_add_event(0, old_ep ? sgeE_EXECHOST_MOD : sgeE_EXECHOST_ADD, 0, 0, host, nullptr, nullptr, ep, packet->gdi_session);
      }
         break;

      case AH_name:
         sge_add_event(0, old_ep ? sgeE_ADMINHOST_MOD : sgeE_ADMINHOST_ADD,
                       0, 0, lGetHost(ep, AH_name), nullptr, nullptr, ep, packet->gdi_session);
         break;

      case SH_name:
         sge_add_event(0, old_ep ? sgeE_SUBMITHOST_MOD : sgeE_SUBMITHOST_ADD,
                       0, 0, lGetHost(ep, SH_name), nullptr, nullptr, ep, packet->gdi_session);
         break;
   }

   DRETURN(0);
}

/* ------------------------------------------------------------ */

void
sge_mark_unheard(lListElem *hep, u_long64 gdi_session) {
   const char *host;
   lList *master_cqueue_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE);

   DENTER(TOP_LAYER);

   host = lGetHost(hep, EH_name);

   if (cl_com_remove_known_endpoint_from_name(host, prognames[EXECD], 1) == CL_RETVAL_OK) {
      DEBUG("set %s/%s/%d to unheard\n", host, prognames[EXECD], 1);
   }

   if (lGetUlong64(hep, EH_lt_heard_from) != 0) {
      host_trash_nonstatic_load_values(hep);
      cqueue_list_set_unknown_state(master_cqueue_list, host, true, true, gdi_session);

      lSetUlong64(hep, EH_lt_heard_from, 0);

      // the host does not report any more, rescheduled jobs must not wait for their old runs
      reschedule_clear_deferred_starts_of_host(hep, gdi_session);

      /* add a trigger to enforce limits when they are exceeded */
      sge_host_add_enforce_limit_trigger(host);

      /* hedeby depends on this event */
      sge_add_event(0, sgeE_EXECHOST_MOD, 0, 0, host, nullptr, nullptr, hep, gdi_session);
   }

   DRETURN_VOID;
}

/**
 * @brief Update the global and host specific load values from a load report
 *
 * The full topology string of a topology load value is stored in EH_internal_topology of the host the value
 * belongs to, once that host is looked up (CS-3192); the load value keeps the product-specific version.
 *
 * @param rhost the host that sent the report
 * @param real_host the real host of a simulated host, or nullptr
 * @param lp the load report list (LR)
 * @param gdi_session the GDI session of the request
 */
void
sge_update_load_values(const char *rhost, const char* real_host, lList *lp, u_long64 gdi_session) {
   lListElem *ep, **hepp = nullptr;
   lListElem *lep;
   lListElem *global_ep = nullptr;
   lListElem *host_ep = nullptr;
   lListElem *real_ep = nullptr;
   bool statics_changed = false;
   lList *answer_list = nullptr;
   lList *master_cqueue_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE);
   const lList *master_ehost_list = *ocs::DataStore::get_master_list(SGE_TYPE_EXECHOST);

   DENTER(TOP_LAYER);

   /* JG: TODO: this time should better come with the report.
    *           it is the time when the reported values were valid.
    */
   u_long64 now = sge_get_gmt64();

   host_ep = lGetElemHostRW(master_ehost_list, EH_name, rhost);
   if (host_ep == nullptr) {
      /* report from unknown host arrived, ignore it */
      DRETURN_VOID;
   }

   // get real host element if we handle a simulated host
   if (real_host != nullptr) {
      real_ep = lGetElemHostRW(master_ehost_list, EH_name, real_host);
   }

   /* 
    * if rhost is unknown set him to known
    */
   if (lGetUlong64(host_ep, EH_lt_heard_from) == 0) {
      cqueue_list_set_unknown_state(master_cqueue_list, rhost, true, false, gdi_session);

      /* remove a trigger to enforce limits when they are exceeded */
      sge_host_remove_enforce_limit_trigger(rhost);

      lSetUlong64(host_ep, EH_lt_heard_from, sge_get_gmt64());
   }

   host_ep = nullptr;
   /* loop over all received load values */
   for_each_rw(ep, lp) {
      /* get name, value and other info */
      const char *name = lGetString(ep, LR_name);
      const char *value = lGetString(ep, LR_value);
      const char *host = lGetHost(ep, LR_host);
      u_long32 global = lGetUlong(ep, LR_global);
      u_long32 is_static = lGetUlong(ep, LR_is_static);

      /* erroneous load report */
      if (!name || !value || !host) {
         continue;
      }

      // the full topology string of a topology load value, stored once the host of the value is known
      std::optional<std::string> internal_topology;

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
            value = lGetString(real_ep, EH_internal_topology);
         }

         // Keep the original value for the host element and a product-specific version as load value; the host
         // element is the one of this load value, known only after the host lookup below (CS-3192)
         ocs::TopologyString topology(value);
         internal_topology = topology.to_string(true, true, true, false, false, false);
         lSetString(ep, LR_value, topology.to_product_topology_string().c_str());
         value = lGetString(ep, LR_value);
      }

      /* update load value list of reported host */
      if (*hepp == nullptr || sge_hostcmp(host, lGetHost(*hepp, EH_name)) != 0) {
         if (*hepp != nullptr) {
            /* we have a host change, send events for the previous one */
            sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                            0, 0, lGetHost(*hepp, EH_name), nullptr, nullptr,
                            host_ep, nullptr, nullptr, true, statics_changed, gdi_session);
            ocs::ReportingFileWriter::create_host_records(&answer_list, *hepp, now);
            statics_changed = false;
         }

         /* get the new host */
         *hepp = lGetElemHostRW(master_ehost_list, EH_name, host);
         if (*hepp == nullptr) {
            INFO(MSG_CANT_ASSOCIATE_LOAD_SS, rhost, host);
            continue;
         }
      }

      // the full topology string goes to the host this load value belongs to (CS-3192)
      if (internal_topology) {
         lSetString(*hepp, EH_internal_topology, internal_topology->c_str());
      }

      if (is_static == 2) {
         /* remove old load value */
         lep = lGetSubStrRW(*hepp, HL_name, name, EH_load_list);

         lRemoveElem(lGetListRW(*hepp, EH_load_list), &lep);
      } else {
         /* add a new load value */
         lep = lGetSubStrRW(*hepp, HL_name, name, EH_load_list);
         if (lep == nullptr) {
            lep = lAddSubStr(*hepp, HL_name, name, EH_load_list, HL_Type);
            DPRINTF("%s: adding load value: " SFQ " = " SFQ "\n", host, name, value);
            if (is_static == 1) {
               statics_changed = true;
            }
         } else {
            /* replace an existing load value */
            if (is_static == 1) {
               if (sge_strnullcmp(value, lGetString(lep, HL_value)) != 0) {
                  statics_changed = true;
               }
            }
         }

         /* copy value */
         lSetString(lep, HL_value, value);
         lSetUlong64(lep, HL_last_update, now);
         lSetBool(lep, HL_is_static, is_static);
      }
   }

   /*
   ** if static load values (eg arch) have changed
   ** then spool
   */
   if (hepp != nullptr && *hepp != nullptr) {
      sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                      0, 0, lGetHost(*hepp, EH_name), nullptr, nullptr,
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

/* ----------------------------------------

   trash old load values 
   
*/
void
sge_load_value_cleanup_handler(te_event_t anEvent, monitoring_t *monitor) {
   lListElem *hep;
   const char *host;
   u_long64 timeout;
   lListElem *global_host_elem = nullptr;
   lListElem *template_host_elem = nullptr;
   u_long64 now = sge_get_gmt64();
   bool simulate_execds = mconf_get_simulate_execds();
   lList *master_exechost_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);
   lList *master_cqueue_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE);

   DENTER(TOP_LAYER);

   MONITOR_WAIT_TIME(SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE), monitor);

   /* get "global" element pointer */
   global_host_elem = host_list_locate(master_exechost_list, SGE_GLOBAL_NAME);
   /* get "template" element pointer */
   template_host_elem = host_list_locate(master_exechost_list, SGE_TEMPLATE_NAME);
   /* take each host including the "global" host */
   for_each_rw(hep, master_exechost_list) {
      unsigned long last_heard;
      if (hep == template_host_elem || hep == global_host_elem) {
         continue;
      }

      host = lGetHost(hep, EH_name);

      /* do not trash load values of simulated hosts */
      if (simulate_execds) {
         const lListElem *load_report_host = lGetSubStr(hep, CE_name, "load_report_host", EH_consumable_config_list);
         if (load_report_host != nullptr) {
            const char *real_host = lGetString(load_report_host, CE_stringval);
            if (real_host != nullptr && sge_hostcmp(real_host, host) != 0) {
               DPRINTF("skip trashing load values for host %s simulated by %s\n", host, real_host);
               continue;
            }
         }
      }

      if (lGetUlong64(hep, EH_lt_heard_from) == 0) {
         /* host is already unknown, nothing to trash */
         continue;
      }

      cl_commlib_get_last_message_time((cl_com_get_handle(prognames[QMASTER], 0)),
                                       (char *) host, (char *) prognames[EXECD], 1, &last_heard);


      timeout = host_unheard_timeout(hep);
      if (now <= sge_gmt32_to_gmt64((u_long32)last_heard) + timeout) {
         continue;
         /* host is known, nothing to trash */
      }

      lSetUlong64(hep, EH_lt_heard_from, 0);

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

   SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);

   DRETURN_VOID;
}

u_long32
load_report_interval(lListElem *hep) {
   u_long32 timeout;
   const char *host;

   DENTER(TOP_LAYER);

   host = lGetHost(hep, EH_name);

   /* cache load report interval in exec host to prevent host name resolving each epoch */
   timeout = lGetUlong(hep, EH_load_report_interval);
   if (mconf_is_new_config() || timeout == 0) {
      lListElem *conf_entry = nullptr;

      if ((conf_entry = sge_get_configuration_entry_by_name(host, "load_report_time")) != nullptr) {
         if (parse_ulong_val(nullptr, &timeout, TYPE_TIM, lGetString(conf_entry, CF_value), nullptr, 0) == 0) {
            ERROR(MSG_OBJ_LOADREPORTIVAL_SS, host, lGetString(conf_entry, CF_value));
            timeout = 120;
         }

         lFreeElem(&conf_entry);
      }

      DPRINTF("%s: load value timeout for host %s is " sge_u32 "\n", __func__, host, timeout);

      lSetUlong(hep, EH_load_report_interval, timeout);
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
 * @param hep the execution host (EH_Type), its load report interval is cached in it
 * @return the timeout in microseconds
 */
u_long64
host_unheard_timeout(lListElem *hep) {
   DENTER(TOP_LAYER);

   u_long64 timeout = sge_gmt32_to_gmt64(MAX(load_report_interval(hep) * 3,
                                             mconf_get_max_unheard()));

   DRETURN(timeout);
}

static void
exec_host_change_queue_version(const char *exechost_name, u_long64 gdi_session) {
   const lListElem *cqueue = nullptr;
   bool change_all = (strcasecmp(exechost_name, SGE_GLOBAL_NAME) == 0) ? true : false;
   lList *master_cqueue_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE);

   DENTER(TOP_LAYER);

   for_each_ep(cqueue, master_cqueue_list) {
      const lList *qinstance_list = lGetList(cqueue, CQ_qinstances);
      lListElem *qinstance = nullptr;
      lListElem *next_qinstance = nullptr;
      const void *iterator = nullptr;

      if (change_all) {
         next_qinstance = lFirstRW(qinstance_list);
      } else {
         next_qinstance = lGetElemHostFirstRW(qinstance_list, QU_qhostname, exechost_name, &iterator);
      }
      while ((qinstance = next_qinstance)) {
         const char *name;
         lList *answer_list = nullptr;

         if (change_all) {
            next_qinstance = lNextRW(qinstance);
            name = SGE_GLOBAL_NAME;
         } else {
            next_qinstance = lGetElemHostNextRW(qinstance_list, QU_qhostname, exechost_name, &iterator);
            name = exechost_name;
         }
         DPRINTF(SFQ " has changed. Increasing qversion of" SFQ "\n", name, lGetString(qinstance, QU_full_name));
         qinstance_increase_qversion(qinstance);
         sge_event_spool(&answer_list, 0, sgeE_QINSTANCE_MOD,
                         0, 0, lGetString(qinstance, QU_qname),
                         lGetHost(qinstance, QU_qhostname), nullptr,
                         qinstance, nullptr, nullptr, true, false, gdi_session);
         answer_list_output(&answer_list);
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
void
sge_gdi_kill_exechost(ocs::gdi::Packet *packet, ocs::gdi::Task *task) {
   const lList *master_manager_list = *ocs::DataStore::get_master_list(SGE_TYPE_MANAGER);

   DENTER(GDI_LAYER);

   if (!manop_is_manager(packet, master_manager_list)) {
      ERROR(SFNMAX, MSG_OBJ_SHUTDOWNPERMS);
      answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_ENOMGR, ANSWER_QUALITY_ERROR);
      DRETURN_VOID;
   }

   master_kill_execds(packet, task);
   DRETURN_VOID;
}

/******************************************************************
   We have to tell execd(s) to terminate. 

   request->lp is a lList of Type ID_Type.
      If the first ID_str is nullptr, we have to kill all execd's.
      Otherwise, every ID_str describes an execd to kill.
      If ID_force is 1, we have to kill jobs, too.
      If ID_force is 0, we don't kill jobs.
 *******************************************************************/
static void
master_kill_execds(ocs::gdi::Packet *packet, ocs::gdi::Task *task) {
   int kill_jobs;
   lListElem *lel;
   const lListElem *rep;
   char host[CL_MAXHOSTNAMELEN];
   const char *hostname;
   lList *master_ehost_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);

   DENTER(TOP_LAYER);

   if (lGetString(lFirst(task->data_list), ID_str) == nullptr) {
      /* this means, we have to kill every execd. */

      kill_jobs = lGetUlong(lFirst(task->data_list), ID_force) ? 1 : 0;
      /* walk over exechost list and send every exechosts execd a
         notification */
      for_each_rw(lel, master_ehost_list) {
         hostname = lGetHost(lel, EH_name);
         if (strcmp(hostname, SGE_TEMPLATE_NAME) && strcmp(hostname, SGE_GLOBAL_NAME)) {
            notify(lel, packet, task, kill_jobs, 0);

            /* RU: */
            /* initiate timer for this host which turns into unknown state */
            reschedule_unknown_trigger(lel);
         }
      }
      if (lGetNumberOfElem(task->answer_list) == 0) {
         /* no exechosts have been killed */
         DPRINTF(MSG_SGETEXT_NOEXECHOSTS);
         INFO(SFNMAX, MSG_SGETEXT_NOEXECHOSTS);
         answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   } else {
      /* only specified exechosts should be killed. */

      /* walk over list with execd's to kill */
      for_each_ep(rep, task->data_list) {
         if ((getuniquehostname(lGetString(rep, ID_str), host, 0)) != CL_RETVAL_OK) {
            WARNING(MSG_SGETEXT_CANTRESOLVEHOST_S, lGetString(rep, ID_str));
            answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
         } else {
            if ((lel = host_list_locate(master_ehost_list, host))) {
               kill_jobs = lGetUlong(rep, ID_force) ? 1 : 0;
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
               WARNING(MSG_SGETEXT_ISNOEXECHOST_S, host);
               answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
            }
         }
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Notify the execd on a host to shut down, optionally mark the jobs it is master host of as deleted
 *
 * @param lel the execution host
 * @param packet the request packet
 * @param task the request task, receives the answers
 * @param kill_jobs whether the jobs of the host are killed as well
 * @param force notify the execd also when qmaster has not heard from it
 */
static void
notify(lListElem *lel, ocs::gdi::Packet *packet, ocs::gdi::Task *task, int kill_jobs, int force) {
   DENTER(TOP_LAYER);

   const char *action_str = kill_jobs ? MSG_NOTIFY_SHUTDOWNANDKILL : MSG_NOTIFY_SHUTDOWN;
   const char *hostname = lGetHost(lel, EH_name);

   unsigned long last_heard_from;
   cl_commlib_get_last_message_time((cl_com_get_handle(prognames[QMASTER], 0)),
                                    (char *) hostname, (char *) prognames[EXECD], 1, &last_heard_from);
   bool execd_alive = last_heard_from > 0;

   if (!force && !execd_alive) {
      WARNING(MSG_OBJ_NOEXECDONHOST_S, hostname);
      answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
   } else {
      int result = host_notify_about_kill(lel, kill_jobs);
      if (result != 0) {
         INFO(MSG_COM_NONOTIFICATION_SSS, action_str, (execd_alive ? "" : MSG_OBJ_UNKNOWN), hostname);
         answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_EDENIED2HOST, ANSWER_QUALITY_ERROR);
      } else {
         INFO(MSG_COM_NOTIFICATION_SSS, action_str, (execd_alive ? "" : MSG_OBJ_UNKNOWN), hostname);
         answer_list_add(&(task->answer_list), SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
      // the log buffer is the argument, not the format (CS-3596)
      DPRINTF(SFNMAX "\n", SGE_EVENT);
   }

   if (kill_jobs) {
      char sge_mail_subj[1024];
      char sge_mail_body[1024];

      /* mark killed jobs as deleted */
      lList *master_job_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_JOB);
      lListElem *jep;
      for_each_rw(jep, master_job_list) {
         lListElem *jatep;
         const lList *mail_users = lGetList(jep, JB_mail_list);
         u_long32 mail_options = lGetUlong(jep, JB_mail_options);

         for_each_rw(jatep, lGetList(jep, JB_ja_tasks)) {
            const lList *gdil = lGetList(jatep, JAT_granted_destin_identifier_list);
            if (gdil != nullptr) {
               if (sge_hostcmp(lGetHost(lFirst(gdil), JG_qhostname), hostname) == 0) {
                  /*   send mail to users if requested                  */
                  if (VALID(MAIL_AT_ABORT, mail_options) && !(lGetUlong(jatep, JAT_state) & JDELETED)) {
                     lUlong jep_JB_job_number;
                     const char *jep_JB_job_name;

                     jep_JB_job_number = lGetUlong(jep, JB_job_number);
                     jep_JB_job_name = lGetString(jep, JB_job_name);

                     snprintf(sge_mail_subj, sizeof(sge_mail_subj), MSG_MAIL_JOBKILLEDSUBJ_US,
                              jep_JB_job_number, jep_JB_job_name);
                     snprintf(sge_mail_body, sizeof(sge_mail_body), MSG_MAIL_JOBKILLEDBODY_USS,
                              jep_JB_job_number, jep_JB_job_name, hostname);
                     cull_mail(QMASTER, mail_users, sge_mail_subj, sge_mail_body, "job abortion");
                  }

                  /* this job has the killed exechost as master host */
                  u_long32 state = lGetUlong(jatep, JAT_state);
                  SETBIT(JDELETED, state);
                  lSetUlong(jatep, JAT_state, state);

                  /* spool job and propagate state change to event clients */
                  lList *answer_list = nullptr;
                  sge_event_spool(&answer_list, 0, sgeE_JATASK_MOD, lGetUlong(jep, JB_job_number),
                                  lGetUlong(jatep, JAT_task_number), nullptr, nullptr, nullptr,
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


/****
 **** sge_execd_startedup
 ****
 **** gdi call for old request starting_up.
 ****/
/** @brief Marks an exec host as automatically added.
 *
 * The marker is stored in the joker of the exec host, which is spooled, so that the host is still
 * known to have been added automatically after a restart of the qmaster. Its value is the time of
 * the registration.
 *
 * @param hep the exec host to mark
 * @param gdi_session the gdi session of the execd registration
 */
static void
host_mark_as_auto_added(lListElem *hep, u_long64 gdi_session) {
   DENTER(TOP_LAYER);

   DSTRING_STATIC(dstr, 32);
   sge_dstring_sprintf(&dstr, sge_u64, sge_get_gmt64());

   lListElem *joker = lAddSubStr(hep, VA_variable, EH_JOKER_AUTO_ADDED, EH_joker, VA_Type);
   lSetString(joker, VA_value, sge_dstring_get_string(&dstr));

   lList *answer_list = nullptr;
   sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD, 0, 0, lGetHost(hep, EH_name),
                   nullptr, nullptr, hep, nullptr, nullptr, true, true, gdi_session);
   answer_list_output(&answer_list);

   DRETURN_VOID;
}

/** @brief Adds an exec host which added itself to the cluster to a host group.
 *
 * The host group is created if it does not exist yet, else the host is appended to its host list.
 * Queue instances for the new host appear through the host group resolution of the cluster queues
 * which use the host group, nothing has to be done for them here.
 *
 * @param packet the gdi packet of the execd registration
 * @param task the gdi task of the execd registration
 * @param hostname name of the host to add
 * @param hgroup_name name of the host group, including the leading @ character
 * @param monitor monitoring structure
 * @return true if the host is part of the host group, false on error
 */
static bool
host_add_to_hgroup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname,
                   const char *hgroup_name, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const lList *master_hgroup_list = *ocs::DataStore::get_master_list(SGE_TYPE_HGROUP);
   const lListElem *old_hgroup = hgroup_list_locate(master_hgroup_list, hgroup_name);
   int add = old_hgroup == nullptr ? 1 : 0;
   lList *href_list = nullptr;

   if (add == 0) {
      // the host can already be part of the host group, e.g. when it was removed from the exec host
      // list but not from the host group
      if (lGetElemHost(lGetList(old_hgroup, HGRP_host_list), HR_name, hostname) != nullptr) {
         DPRINTF("host " SFQ " is already part of host group " SFQ "\n", hostname, hgroup_name);
         DRETURN(true);
      }
      href_list = lCopyList(nullptr, lGetList(old_hgroup, HGRP_host_list));
   }
   lAddElemHost(&href_list, HR_name, hostname, HR_Type);

   bool ret = true;
   lList *answer_list = nullptr;
   lListElem *hgroup = hgroup_create(&answer_list, hgroup_name, href_list, true);
   if (hgroup == nullptr) {
      lFreeList(&href_list);
      ret = false;
   } else {
      lList *tmp_list = nullptr;
      gdi_object_t *object = get_gdi_object(ocs::gdi::Target::SGE_HGRP_LIST);

      if (sge_gdi_add_mod_generic(packet, task, &answer_list, hgroup, add, object,
                                  component_get_username(), component_get_qualified_hostname(),
                                  ocs::gdi::Command::SGE_GDI_NONE,
                                  ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &tmp_list, monitor) != STATUS_OK) {
         ret = false;
      }
      lFreeList(&tmp_list);
      lFreeElem(&hgroup);
   }
   answer_list_output(&answer_list);

   DRETURN(ret);
}

/** @brief Takes a host out of every host group which names it.
 *
 * The host group itself is kept even when it becomes empty: an administrator may have built
 * cluster queues on it, and those would lose their configuration with it.
 *
 * @param packet the gdi packet of the request
 * @param task the gdi task of the request
 * @param hostname name of the host to take out
 * @param monitor monitoring structure
 * @return true if the host is in no host group any more, false if one of them could not be changed
 */
static bool
host_remove_from_hgroups(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname,
                         monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   bool ret = true;

   // the list itself is re-read on every pass below, because modifying a host group replaces the
   // element and may even replace the list
   const lList **master_hgroup_list = ocs::DataStore::get_master_list(SGE_TYPE_HGROUP);

   // the host groups to change are collected first: the list is modified while we work on it
   std::vector<std::string> hgroup_names;
   const lListElem *hgroup;
   for_each_ep(hgroup, *master_hgroup_list) {
      if (lGetElemHost(lGetList(hgroup, HGRP_host_list), HR_name, hostname) != nullptr) {
         hgroup_names.emplace_back(lGetHost(hgroup, HGRP_name));
      }
   }

   for (const std::string &hgroup_name : hgroup_names) {
      const lListElem *old_hgroup = hgroup_list_locate(*master_hgroup_list, hgroup_name.c_str());
      if (old_hgroup == nullptr) {
         continue;
      }

      // the new host list is the old one without this host
      lList *href_list = lCopyList(nullptr, lGetList(old_hgroup, HGRP_host_list));
      lListElem *href = lGetElemHostRW(href_list, HR_name, hostname);
      lRemoveElem(href_list, &href);

      lList *answer_list = nullptr;
      lListElem *new_hgroup = hgroup_create(&answer_list, hgroup_name.c_str(), href_list, true);
      if (new_hgroup == nullptr) {
         lFreeList(&href_list);
         ret = false;
      } else {
         lList *tmp_list = nullptr;
         gdi_object_t *object = get_gdi_object(ocs::gdi::Target::SGE_HGRP_LIST);

         if (sge_gdi_add_mod_generic(packet, task, &answer_list, new_hgroup, 0, object,
                                     component_get_username(), component_get_qualified_hostname(),
                                     ocs::gdi::Command::SGE_GDI_NONE,
                                     ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &tmp_list,
                                     monitor) != STATUS_OK) {
            ret = false;
         }
         lFreeList(&tmp_list);
         lFreeElem(&new_hgroup);
      }
      answer_list_output(&answer_list);
   }

   DRETURN(ret);
}

/** @brief Whether jobs are running on an exec host.
 *
 * @param hostname name of the exec host
 * @return true if at least one slot of one of its queue instances is in use
 */
static bool
host_has_running_jobs(const char *hostname) {
   DENTER(TOP_LAYER);

   const lListElem *cqueue;
   for_each_ep(cqueue, *ocs::DataStore::get_master_list(SGE_TYPE_CQUEUE)) {
      const lListElem *qinstance = lGetSubHost(cqueue, QU_qhostname, hostname, CQ_qinstances);

      if (qinstance != nullptr && qinstance_slots_used(qinstance) > 0) {
         DRETURN(true);
      }
   }

   DRETURN(false);
}

/** @brief Removes exec hosts which added themselves and went silent.
 *
 * A host which added itself through one of the qmaster_params AUTO_ADD_HOSTS rules is marked in
 * its joker. When the qmaster_params AUTO_REMOVE_HOSTS_AFTER names a time and such a host has
 * been unknown for that long, it is taken out of its host groups and deleted from the exec host
 * list, which removes its queue instances with it. This is what keeps a cloud node which
 * disappeared without a shutdown from showing up in qhost and qstat forever.
 *
 * A host which an administrator added is never removed, however long it has been unreachable, and
 * a host which still has jobs running is kept until they are gone. A host which cannot be deleted,
 * because it is still referenced somewhere, loses its marker, so that the attempt is not repeated
 * on every tick - the same way the cleanup of the automatic users gives up.
 *
 * EH_lt_heard_from is not a rolling timestamp: it holds the time at which a host became known and
 * is set back to 0 once the qmaster declares the host unknown, which happens after max_unheard.
 * It therefore says whether a host is alive but not for how long it has been gone, so the moment
 * a host is first seen unknown is remembered here. That also gives the behaviour a restart of the
 * qmaster needs: the memory starts out empty, so the time is measured from the first run of this
 * handler rather than from a last contact nobody recorded. With classic spooling the marker in
 * the joker does not survive a restart either, and such a host is then not removed at all.
 *
 * @param anEvent the timed event that fired
 * @param monitor monitoring structure
 */
void
sge_automatic_host_cleanup_handler(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // when each host was first seen unknown, by host name. Only this handler touches it, and it
   // runs in the timer thread alone
   static std::map<std::string, u_long64> unknown_since;

   u_long32 remove_after = mconf_get_auto_remove_hosts_after();
   if (remove_after == 0) {
      // nothing is removed, and what we remembered is of no use when it is switched on again
      unknown_since.clear();
      DRETURN_VOID;
   }

   u_long64 now = sge_get_gmt64();
   u_long64 limit = sge_gmt32_to_gmt64(remove_after);

   MONITOR_WAIT_TIME(SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE), monitor);
   lList **master_ehost_list = ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);

   // not for_each_ep(): hosts are deleted from the list we walk
   lListElem *next = lFirstRW(*master_ehost_list);
   while (next != nullptr) {
      lListElem *hep = next;
      next = lNextRW(hep);

      // a copy: sge_del_host() frees hep, and the name is still needed afterwards
      const std::string hostname_str = lGetHost(hep, EH_name);
      const char *hostname = hostname_str.c_str();

      // a host which an administrator added carries no marker and is never removed
      if (lGetSubStr(hep, VA_variable, EH_JOKER_AUTO_ADDED, EH_joker) == nullptr) {
         unknown_since.erase(hostname);
         continue;
      }

      // a host we have heard from is alive, whenever that was
      if (lGetUlong64(hep, EH_lt_heard_from) != 0) {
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

      ocs::gdi::Packet packet;
      ocs::gdi::Task task;
      packet.gdi_session = ocs::SessionManager::GDI_SESSION_NONE;

      u_long64 unknown_for = now - it->second;
      lList *answer_list = nullptr;
      bool removed = false;
      if (host_remove_from_hgroups(&packet, &task, hostname, monitor)) {
         char ruser[] = "qmaster";
         char rhost[CL_MAXHOSTNAMELEN];
         strncpy(rhost, component_get_qualified_hostname(), sizeof(rhost) - 1);
         rhost[sizeof(rhost) - 1] = '\0';

         const lList *master_hgroup_list = *ocs::DataStore::get_master_list(SGE_TYPE_HGROUP);
         removed = sge_del_host(&packet, &task, hep, &answer_list, ruser, rhost,
                                ocs::gdi::Target::SGE_EH_LIST, master_hgroup_list) == STATUS_OK;
      }
      answer_list_output(&answer_list);

      if (removed) {
         INFO(MSG_AUTOREMOVEHOSTS_REMOVED_SU, hostname,
              static_cast<u_long32>(sge_gmt64_to_gmt32(unknown_for)));
      } else {
         // do not try again on every tick, treat the host as one an administrator added
         ERROR(MSG_AUTOREMOVEHOSTS_FAILED_S, hostname);
         lListElem *joker = lGetSubStrRW(hep, VA_variable, EH_JOKER_AUTO_ADDED, EH_joker);
         lRemoveElem(lGetListRW(hep, EH_joker), &joker);
      }
      unknown_since.erase(hostname);
   }
   SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);

   DRETURN_VOID;
}

int
sge_execd_startedup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, lListElem *host, lList **alpp, char *ruser, char *rhost, u_long32 target,
                    monitoring_t *monitor, bool is_restart) {
   lListElem *hep, *cqueue;
   dstring ds;
   char buffer[256];
   lList *master_ehost_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);
   lList *master_cqueue_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE);

   DENTER(TOP_LAYER);

   sge_dstring_init(&ds, buffer, sizeof(buffer));

   if (!host || !ruser || !rhost) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   bool host_was_added = false;
   hep = host_list_locate(master_ehost_list, rhost);
   if (!hep) {
      if (sge_add_host_of_type(packet, task, rhost, ocs::gdi::Target::SGE_EH_LIST, monitor) < 0) {
         ERROR(MSG_OBJ_INVALIDHOST_S, rhost);
         answer_list_add(alpp, SGE_EVENT, STATUS_DENIED, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_DENIED);
      }

      hep = host_list_locate(master_ehost_list, rhost);
      if (!hep) {
         ERROR(MSG_OBJ_NOADDHOST_S, rhost);
         answer_list_add(alpp, SGE_EVENT, STATUS_DENIED, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_DENIED);
      }
      host_was_added = true;
   }

   lSetUlong(hep, EH_report_seqno, 0);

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
      for_each_rw (cqueue, master_cqueue_list) {
         const lList *qinstance_list = lGetList(cqueue, CQ_qinstances);
         lListElem *qinstance = lGetElemHostRW(qinstance_list, QU_qhostname, rhost);

         if (qinstance != nullptr) {
            if (sge_qmaster_qinstance_set_initial_state(qinstance, packet->gdi_session)) {
               lList *answer_list = nullptr;

               qinstance_increase_qversion(qinstance);
               sge_event_spool(&answer_list, 0, sgeE_QINSTANCE_MOD, 0, 0, lGetString(qinstance, QU_qname),
                               rhost, nullptr, qinstance, nullptr, nullptr, true, true, packet->gdi_session);
               answer_list_output(&answer_list);
            }
         }
      }
   }

   DPRINTF("=====>STARTING_UP: %s %s on >%s< is starting up\n",
           feature_get_product_name(FS_SHORT_VERSION, &ds), "execd", rhost);

   INFO(MSG_LOG_REGISTER_SS, "execd", rhost);
   answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_ERROR);

   DRETURN(STATUS_OK);
}


static int
verify_scaling_list(lList **answer_list, lListElem *host) {
   DENTER(TOP_LAYER);
   bool ret = true;
   const lListElem *hs_elem;
   const lList *master_centry_list = *ocs::DataStore::get_master_list(SGE_TYPE_CENTRY);

   for_each_ep(hs_elem, lGetList(host, EH_scaling_list)) {
      const char *name = lGetString(hs_elem, HS_name);
      lListElem *centry = centry_list_locate(master_centry_list, name);

      if (centry == nullptr) {
         ERROR(MSG_OBJ_NOSCALING4HOST_SS, name, lGetHost(host, EH_name));
         answer_list_add(answer_list, SGE_EVENT,
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         ret = false;
         break;
      }
   }
   DRETURN(ret ? STATUS_OK : STATUS_EUNKNOWN);
}

/****** sge_host_qmaster/host_diff_sublist() ***********************************
*  NAME
*     host_diff_sublist() -- Diff exechost sublists
*
*  SYNOPSIS
*     static void host_diff_sublist(const lListElem *new_host, const lListElem *old_host,
*     int snm1, int snm2, int key_nm, const lDescr *dp, lList **new_sublist,
*     lList **old_sublist)
*
*  FUNCTION
*     Makes a diff userset/project sublists of an exec host.
*
*  INPUTS
*     const lListElem *new_host - New exec host (EH_Type)
*     const lListElem *old_host - Old exec host (EH_Type)
*     int snm1             - First exec host sublist field
*     int snm2             - Second exec host sublist field
*     int key_nm           - Field with key in sublist
*     const lDescr *dp     - Type for outgoing sublist arguments
*     lList **new_sublist  - List of new references
*     lList **old_sublist  - List of old references
*
*  NOTES
*     MT-NOTE: host_diff_sublist() is MT safe
*******************************************************************************/
static void
host_diff_sublist(const lListElem *new_host, const lListElem *old_host, int snm1, int snm2, int key_nm,
                  const lDescr *dp, lList **new_sublist, lList **old_sublist) {
   const lListElem *ep;
   const char *p;

   /* collect 'old' entries in 'old_sublist' */
   if (old_host && old_sublist) {
      for_each_ep(ep, lGetList(old_host, snm1)) {
         p = lGetString(ep, key_nm);
         if (!lGetElemStr(*old_sublist, key_nm, p))
            lAddElemStr(old_sublist, key_nm, p, dp);
      }
      for_each_ep(ep, lGetList(old_host, snm2)) {
         p = lGetString(ep, key_nm);
         if (!lGetElemStr(*old_sublist, key_nm, p))
            lAddElemStr(old_sublist, key_nm, p, dp);
      }
   }

   /* collect 'new' entries in 'new_sublist' */
   if (new_host && new_sublist) {
      for_each_ep(ep, lGetList(new_host, snm1)) {
         p = lGetString(ep, key_nm);
         if (!lGetElemStr(*new_sublist, key_nm, p))
            lAddElemStr(new_sublist, key_nm, p, dp);
      }
      for_each_ep(ep, lGetList(new_host, snm2)) {
         p = lGetString(ep, key_nm);
         if (!lGetElemStr(*new_sublist, key_nm, p))
            lAddElemStr(new_sublist, key_nm, p, dp);
      }
   }
}


/****** sge_host_qmaster/host_diff_projects() **********************************
*  NAME
*     host_diff_projects() -- Diff old/new exec host projects
*
*  SYNOPSIS
*     void host_diff_projects(const lListElem *new_host, const lListElem *old_host, lList
*     **new_prj, lList **old_prj)
*
*  FUNCTION
*     A diff new/old is made regarding exec host projects/xprojects.
*     Project references are returned in new_prj/old_prj.
*
*  INPUTS
*     const lListElem *new_host - New exec host (EH_Type)
*     const lListElem *old_host - Old exec host (EH_Type)
*     lList **new_prj      - New project references (US_Type)
*     lList **old_prj      - Old project references (US_Type)
*
*  NOTES
*     MT-NOTE: host_diff_projects() is not MT safe
*******************************************************************************/
void
host_diff_projects(const lListElem *new_host, const lListElem *old_host, lList **new_prj, lList **old_prj) {
   host_diff_sublist(new_host, old_host, EH_prj, EH_xprj, PR_name, PR_Type, new_prj, old_prj);
   lDiffListStr(PR_name, new_prj, old_prj);
}

/****** sge_host_qmaster/host_diff_usersets() **********************************
*  NAME
*     host_diff_usersets() -- Diff old/new exec host usersets
*
*  SYNOPSIS
*     void host_diff_usersets(const lListElem *new_host, const lListElem *old_host, lList
*     **new_acl, lList **old_acl)
*
*  FUNCTION
*     A diff new/old is made regarding exec host acl/xacl.
*     Userset references are returned in new_acl/old_acl.
*
*  INPUTS
*     const lListElem *new_host - New exec host (EH_Type)
*     const lListElem *old_host - Old exec host (EH_Type)
*     lList **new_acl      - New userset references (US_Type)
*     lList **old_acl      - Old userset references (US_Type)
*
*  NOTES
*     MT-NOTE: host_diff_usersets() is not MT safe
*******************************************************************************/
void
host_diff_usersets(const lListElem *new_host, const lListElem *old_host, lList **new_acl, lList **old_acl) {
   host_diff_sublist(new_host, old_host, EH_acl, EH_xacl, US_name, US_Type, new_acl, old_acl);
   lDiffListStr(US_name, new_acl, old_acl);
}


/****** sge_host_qmaster/host_update_categories() ******************************
*  NAME
*     host_update_categories() --  Update categories wrts userset/project
*
*  SYNOPSIS
*     static void host_update_categories(const lListElem *new_hep, const
*     lListElem *old_hep)
*
*  FUNCTION
*     The userset/project information wrts categories is updated based
*     on new/old exec host configuration and events are sent upon
*     changes.
*
*
*  INPUTS
*     const lListElem *new_hep - New exec host (EH_Type)
*     const lListElem *old_hep - Old exec host (EH_Type)
*
*  NOTES
*     MT-NOTE: host_update_categories() is not MT safe
*******************************************************************************/
static void
host_update_categories(const lListElem *new_hep, const lListElem *old_hep, u_long64 gdi_session) {
   lList *old_lp = nullptr, *new_lp = nullptr;

   host_diff_projects(new_hep, old_hep, &new_lp, &old_lp);
   project_update_categories(new_lp, old_lp, gdi_session);
   lFreeList(&old_lp);
   lFreeList(&new_lp);

   host_diff_usersets(new_hep, old_hep, &new_lp, &old_lp);
   userset_update_categories(new_lp, old_lp, gdi_session);
   lFreeList(&old_lp);
   lFreeList(&new_lp);
}

/**
 * @brief Whether a changed fixed value of a host can make a scheduled job unfit for the host (CS-3712)
 *
 * The relation of the complex entry says which direction is a restriction: the scheduler matches a request
 * `req` against the offered value `off` as `req <relop> off`, so with `<=` and `<` a lower value can refuse a
 * request it granted before, with `>=` and `>` a higher one, and with `==`, `!=` any change.
 *
 * @param def the complex entry the value belongs to, CE
 * @param old_ce the value before the change, filled in, CE
 * @param new_ce the value after the change, filled in, CE
 * @return true when the new value may refuse a request the old one granted
 */
static bool
host_fixed_value_restricted(const lListElem *def, const lListElem *old_ce, const lListElem *new_ce) {
   DENTER(TOP_LAYER);
   const u_long32 type = lGetUlong(def, CE_valtype);
   const bool numeric = type == TYPE_INT || type == TYPE_TIM || type == TYPE_MEM || type == TYPE_BOO ||
                        type == TYPE_DOUBLE;
   if (!numeric) {
      // strings and host names are compared for (in)equality only
      DRETURN(sge_strnullcmp(lGetString(old_ce, CE_stringval), lGetString(new_ce, CE_stringval)) != 0);
   }
   const double old_value = lGetDouble(old_ce, CE_doubleval);
   const double new_value = lGetDouble(new_ce, CE_doubleval);
   switch (lGetUlong(def, CE_relop)) {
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
 * @brief The complex entry of a fixed value, nullptr for a consumable or an unknown name (CS-3712)
 *
 * A name no complex entry has is left to the checks that refuse it.
 *
 * @param name the name of the complex attribute, may be nullptr
 * @param master_centry_list the complex entries, CE
 * @return the complex entry when @p name is a fixed (non-consumable) value, else nullptr
 */
static const lListElem *
host_fixed_value_def(const char *name, const lList *master_centry_list) {
   const lListElem *def = nullptr;
   if (name != nullptr) {
      def = lGetElemStr(master_centry_list, CE_name, name);
   }
   if (def != nullptr && lGetUlong(def, CE_consumable) != CONSUMABLE_NO) {
      def = nullptr;
   }
   return def;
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
 * @param old_list the complex_values before the change, CE, may be nullptr
 * @param new_list the complex_values after the change, filled in, CE, may be nullptr
 * @param master_centry_list the complex entries, CE
 * @return true when the queue instances of the host have to get a new version
 */
static bool
host_complex_values_restricted(const lList *old_list, const lList *new_list, const lList *master_centry_list) {
   DENTER(TOP_LAYER);
   bool ret = false;

   // the old values filled in, so that numbers compare as numbers
   lList *old_filled = nullptr;
   if (old_list != nullptr) {
      lList *ignored = nullptr;
      old_filled = lCopyList("", old_list);
      centry_list_fill_request(old_filled, &ignored, master_centry_list, true, false, false);
      lFreeList(&ignored);
   }

   const lListElem *old_ce;
   for_each_ep(old_ce, old_filled) {
      const char *name = lGetString(old_ce, CE_name);
      const lListElem *def = host_fixed_value_def(name, master_centry_list);
      if (def == nullptr) {
         continue;
      }
      if (lGetUlong(old_ce, CE_valtype) == 0) {
         // the old value could not be filled in, so it cannot be compared: assume the worst
         ret = true;
         break;
      }
      const lListElem *new_ce = lGetElemStr(new_list, CE_name, name);
      if (new_ce == nullptr || host_fixed_value_restricted(def, old_ce, new_ce)) {
         ret = true;
         break;
      }
   }
   if (!ret) {
      const lListElem *new_ce;
      for_each_ep(new_ce, new_list) {
         const char *name = lGetString(new_ce, CE_name);
         if (host_fixed_value_def(name, master_centry_list) != nullptr &&
             lGetElemStr(old_filled, CE_name, name) == nullptr) {
            ret = true;
            break;
         }
      }
   }

   lFreeList(&old_filled);
   DRETURN(ret);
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
 * @param cmd The GDI command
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
attr_mod_threshold(lList **alpp, lListElem *ep, lListElem *new_ep, ocs::gdi::Command::Cmd cmd,
                   ocs::gdi::SubCommand::SubCmd sub_command, const char *attr_name, const char *object_name,
                   bool *changed) {

   DENTER(TOP_LAYER);
   const lList *master_centry_list = *ocs::DataStore::get_master_list(SGE_TYPE_CENTRY);
   lList *master_job_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_JOB);
   const lList *master_ar_list = *ocs::DataStore::get_master_list(SGE_TYPE_AR);
   const lList *master_pe_list = *ocs::DataStore::get_master_list(SGE_TYPE_PE);

   /* ---- attribute EH_consumable_config_list */
   if (lGetPosViaElem(ep, EH_consumable_config_list, SGE_NO_ABORT) >= 0) {
      lListElem *tmp_elem = nullptr;

      DPRINTF("got new %s\n", attr_name);

      // reject duplicate entries
      if (ocs::CEntry::has_duplicates(lGetList(ep, EH_consumable_config_list), alpp, "complex_values")) {
         DRETURN(STATUS_EUNKNOWN);
      }

      /* check if corresponding complex attributes exist */
      if (ensure_attrib_available(alpp, ep, EH_consumable_config_list, master_centry_list)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      /* work on a temporary element to allow rollback on error */
      tmp_elem = lCopyElem(new_ep);

      /* the attr_mod_sub_list return boolean and there is stored in the int value, attention true=1 */
      bool sub_list_changed = false;
      if (!attr_mod_sub_list(alpp, tmp_elem, EH_consumable_config_list, CE_name, ep, cmd,
                             sub_command, attr_name, object_name, 0, &sub_list_changed)) {
         lFreeElem(&tmp_elem);
         DRETURN(STATUS_EUNKNOWN);
      }

      // ensure that slots-attribute is part of the list
      if (host_ensure_slots_are_defined(tmp_elem, lGetUlong(new_ep, EH_processors))) {
         DRETURN(STATUS_EUNKNOWN);
      }

      // fill missing attributes in EH_consumable_config_list
      if (centry_list_fill_request(lGetListRW(tmp_elem, EH_consumable_config_list), alpp, master_centry_list, true,
                                   false, false)) {
         lFreeElem(&tmp_elem);
         DRETURN(STATUS_EUNKNOWN);
      }

      // a value list written back unchanged, or a consumable changed, keeps the queue versions (CS-3712)
      const bool restricted = sub_list_changed &&
                              host_complex_values_restricted(lGetList(new_ep, EH_consumable_config_list),
                                                             lGetList(tmp_elem, EH_consumable_config_list),
                                                             master_centry_list);

      // an RSMAP written as a bare amount gets the ids 0 to amount-1 here - has to happen before
      // the resources are debited below, which books the utilization per id
      if (!centry_list_rsmap_expand_implicit_ids(alpp,
                                                 lGetListRW(tmp_elem, EH_consumable_config_list))) {
         lFreeElem(&tmp_elem);
         DRETURN(STATUS_EUNKNOWN);
      }

      // debit resources
      {
         lListElem *jep = nullptr;
         const lListElem *ar_ep;
         const char *host = lGetHost(tmp_elem, EH_name);
         int global_host = !strcmp(SGE_GLOBAL_NAME, host);

         // initialize booking
         lSetList(tmp_elem, EH_resource_utilization, nullptr);
         debit_host_consumable(nullptr, nullptr, nullptr, nullptr, tmp_elem, master_centry_list, 0, true, true, nullptr);

         // do the resource booking
         for_each_rw (jep, master_job_list) {
            const lListElem *jatep = nullptr;

            for_each_ep(jatep, lGetList(jep, JB_ja_tasks)) {
               const lList *gdil = lGetList(jatep, JAT_granted_destin_identifier_list);
               int slots;
               bool is_master_task = false;
               const void *iterator = nullptr;
               const lListElem *pe = lGetObject(jatep, JAT_pe_object);
               const lList *granted_resources_list = lGetList(jatep, JAT_granted_resources_list);

               if (global_host || (lFirst(gdil) == lGetElemHostFirst(gdil, JG_qhostname, host, &iterator))) {
                  is_master_task = true;
               }

               slots = nslots_granted(gdil, global_host ? nullptr : host);

               if (slots > 0) {
                  // do_per_host_booking is true, we book on one host once
                  debit_host_consumable(jep, jatep, granted_resources_list, pe, tmp_elem, master_centry_list, slots, is_master_task, true, nullptr);
               }
            }
         }

         for_each_ep(ar_ep, master_ar_list) {
            const lList *gdil = lGetList(ar_ep, AR_granted_slots);
            const void *iterator = nullptr;
            const lListElem *gdil_ep = lGetElemHostFirst(gdil, JG_qhostname, host, &iterator);

            // in case the master task is running on this host, need to book per JOB consumables
            bool is_master_task = false;
            if (gdil_ep == lFirst(gdil)) {
               is_master_task = true;
            }

            // we book per host consumables once
            bool do_per_host_booking = true;

            const char *pe_name = lGetString(ar_ep, AR_granted_pe);
            const lListElem *pe = nullptr;
            if (pe_name != nullptr) {
               pe = pe_list_locate(master_pe_list, pe_name);
            }

            if (gdil_ep != nullptr) {
               lListElem *dummy_job = lCreateElem(JB_Type);
               job_set_hard_resource_list(dummy_job, lCopyList(nullptr, lGetList(ar_ep, AR_resource_list)));

               while (gdil_ep != nullptr) {
                  rc_add_job_utilization(gdil_ep, dummy_job, pe, 0, SCHEDULING_RECORD_ENTRY_TYPE_RESERVING,
                                         tmp_elem, master_centry_list, lGetUlong(gdil_ep, JG_slots),
                                         EH_consumable_config_list, EH_resource_utilization, host,
                                         lGetUlong64(ar_ep, AR_start_time), lGetUlong64(ar_ep, AR_duration),
                                         HOST_TAG, false, is_master_task, do_per_host_booking,
                                         lGetList(ar_ep, AR_granted_resources_list));
                  is_master_task = false;
                  do_per_host_booking = false;
                  gdil_ep = lGetElemHostNext(gdil, JG_qhostname, host, &iterator);
               }
               lFreeElem(&dummy_job);
            }
         }
      }

      if (ar_list_has_reservation_due_to_host_complex_attr(master_ar_list, alpp,
                                                           tmp_elem, master_centry_list)) {
         lFreeElem(&tmp_elem);
         DRETURN(STATUS_EUNKNOWN);
      }

      /* copy back the consumable config and resource utilization lists to new exec host object */
      {
         lList *t = nullptr;
         lXchgList(tmp_elem, EH_consumable_config_list, &t);
         lXchgList(new_ep, EH_consumable_config_list, &t);
         lXchgList(tmp_elem, EH_consumable_config_list, &t);

         t = nullptr;
         lXchgList(tmp_elem, EH_resource_utilization, &t);
         lXchgList(new_ep, EH_resource_utilization, &t);
         lXchgList(tmp_elem, EH_resource_utilization, &t);
      }

      lFreeElem(&tmp_elem);

      // only now new_ep holds the change; an error above left it as it was
      *changed = restricted;
   }

   DRETURN(0);
}





