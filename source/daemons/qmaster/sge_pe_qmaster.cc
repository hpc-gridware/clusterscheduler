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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Parallel environments, and the slots booked against them
 */
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "uti/ocs_startup_progress.h"
#include "uti/config_file.h"
#include "uti/ocs_Bits.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/ocs_DataStore.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "sched/sge_job_schedd.h"

#include "spool/sge_spooling.h"

#include "sge.h"
#include "sge_pe_qmaster.h"
#include "evm/sge_event_master.h"
#include "sge_userset_qmaster.h"
#include "sge_utility_qmaster.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "msg_common.h"
#include "msg_qmaster.h"


static char object_name[] = "parallel environment";

static void pe_update_categories(ocs::tom::ConstElement<ocs::tom::PE> new_pe,
                                 ocs::tom::ConstElement<ocs::tom::PE> old_pe, uint64_t gdi_session);

/** @brief Check the references of a parallel environment to other objects
 *
 * The access lists named in `user_lists` and `xuser_lists` must exist. pe_mod() calls it for a request, and phase 1
 * of the qconf write procedure for a parallel environment read from a file, before anything of the batch is written
 * (CS-2916). Reads only the fields the element holds.
 *
 * @param pe the parallel environment or the request, PE
 * @param alpp receives the reason of a failure
 * @param master_userset_list the access lists, US
 * @return true when every access list named exists
 */
bool
pe_verify_references(const ocs::tom::ConstElement<ocs::tom::PE> pe, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                     const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);
   if (pe.has<PE_user_list>() &&
       userset_list_validate_acl_list(pe.get<PE_user_list>(), alpp, master_userset_list) != STATUS_OK) {
      DRETURN(false);
   }
   if (pe.has<PE_xuser_list>() &&
       userset_list_validate_acl_list(pe.get<PE_xuser_list>(), alpp, master_userset_list) != STATUS_OK) {
      DRETURN(false);
   }
   DRETURN(true);
}

/** @brief Apply one attribute change to a parallel environment
 *
 * The modifier of parallel environments, bound in ocs_gdi_hooks<ocs::tom::PE>; see ocs_gdi_add_mod() in
 * sge_c_gdi.cc for the sequence it is called from.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param new_pe the parallel environment as it is to become
 * @param pe the reduced element the client sent; its user lists are normalized and consumed
 * @param add 1 for add, 0 for modify
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @param object the table entry for this object type
 * @param cmd the command being executed
 * @param sub_command what kind of modification this is
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int
pe_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
       const ocs::tom::Element<ocs::tom::PE> new_pe, const ocs::tom::Element<ocs::tom::PE> pe, int add,
       const char *ruser, const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd,
       ocs::gdi::SubCommand sub_command, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   int ret;
   const char *s, *pe_name;
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_ar_list = ocs::DataStore::master_list<SGE_TYPE_AR>();

   /* ---- PE_name */
   if (add) {
      // a nullptr name is refused by verify_obj_name() below
      new_pe.copy_if_present<PE_name>(pe);
   }
   pe_name = new_pe.get<PE_name>();

   /* Name has to be a valid filename without pathchanges */
   if (add && verify_obj_name(alpp, pe_name, MAX_VERIFY_STRING, MSG_OBJ_PE) != STATUS_OK) {
      DRETURN(STATUS_EUNKNOWN);
   }

   /* ---- PE_slots */
   if (pe.has<PE_slots>()) {
      uint32_t pe_slots = pe.get<PE_slots>();

      if (pe_validate_slots(alpp, pe_slots, false) != STATUS_OK) {
         goto ERROR;
      }

      if (ar_list_has_reservation_for_pe_with_slots(master_ar_list, alpp, pe_name, pe_slots)) {
         goto ERROR;
      }
   }
   new_pe.copy_if_present<PE_slots>(pe);

   /* ---- PE_control_slaves */
   new_pe.copy_if_present<PE_control_slaves>(pe);

   /* ---- PE_job_is_first_task */
   new_pe.copy_if_present<PE_job_is_first_task>(pe);

   /* ---- PE_user_list, PE_xuser_list: the access lists named exist (also checked in phase 1 of a qconf write) */
   if (!pe_verify_references(pe, alpp, master_userset_list)) {
      goto ERROR;
   }

   /* ---- PE_user_list */
   if (pe.has<PE_user_list>()) {
      DPRINTF("got new PE_user_list\n");
      normalize_sublist<PE_user_list>(pe);
      if (!attr_mod_sub_list<PE_user_list, US_name>(alpp, new_pe, pe, sub_command, SGE_ATTR_USER_LISTS,
                                                    SGE_OBJ_PE).ok) {
         goto ERROR;
      }
   }

   /* ---- PE_xuser_list */
   if (pe.has<PE_xuser_list>()) {
      DPRINTF("got new QU_axcl\n");
      normalize_sublist<PE_xuser_list>(pe);
      if (!attr_mod_sub_list<PE_xuser_list, US_name>(alpp, new_pe, pe, sub_command, SGE_ATTR_XUSER_LISTS,
                                                     SGE_OBJ_PE).ok) {
         goto ERROR;
      }
   }

   if (pe.has<PE_xuser_list>() ||
       pe.has<PE_user_list>()) {
      if (multiple_occurances<US_name>(alpp, new_pe.get<PE_user_list>(),
                                       new_pe.get<PE_xuser_list>(), pe_name, object_name)) {
         goto ERROR;
      }
   }

   if (attr_mod_procedure<PE_start_proc_args>(alpp, pe, new_pe, "start_proc_args", pe_variables)) {
      goto ERROR;
   }
   if (attr_mod_procedure<PE_stop_proc_args>(alpp, pe, new_pe, "stop_proc_args", pe_variables)) {
      goto ERROR;
   }

   /* -------- PE_allocation_rule */
   if (pe.has<PE_allocation_rule>()) {
      s = pe.get<PE_allocation_rule>();
      if (!pe_validate_allocation_rule(alpp, s, true)) {
         DRETURN(STATUS_EEXIST);
      }
      new_pe.set<PE_allocation_rule>(s);
   }

   /* -------- PE_urgency_slots */
   if (pe.has<PE_urgency_slots>()) {
      s = pe.get<PE_urgency_slots>();
      if (s == nullptr) {
         ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_SGETEXT_MISSINGFIELD_SS,
                      ocs::tom::FieldTraits<PE_urgency_slots>::info.name, "validate_pe");
         DRETURN(STATUS_EEXIST);
      }

      if ((ret = pe_validate_urgency_slots(alpp, s)) != STATUS_OK) {
         DRETURN(ret);
      }
      new_pe.set<PE_urgency_slots>(s);
   }

   /* ---- PE_accounting_summary */
   new_pe.copy_if_present<PE_accounting_summary>(pe);
   /* ---- PE_ignore_slave_requests_on_master_host */
   new_pe.copy_if_present<PE_ignore_slave_requests_on_master_host>(pe);
   /* ---- PE_master_forks_slaves */
   new_pe.copy_if_present<PE_master_forks_slaves>(pe);
   /* ---- PE_daemon_forks_slaves */
   new_pe.copy_if_present<PE_daemon_forks_slaves>(pe);

   /* -------- PE_resource_utilization */
   if (add) {
      if (pe_set_slots_used(new_pe, 0)) {
         ERROR_ANSWER(alpp, STATUS_EMALLOC, SFNMAX, MSG_MEM_MALLOC);
         DRETURN(STATUS_EMALLOC);
      }
   }

   DRETURN(0);

   ERROR:
   DRETURN(STATUS_EUNKNOWN);
}

/** @brief Write a parallel environment to the spool
 *
 * The writer of parallel environments, bound in ocs_gdi_hooks<ocs::tom::PE> (sge_c_gdi.cc).
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param pep the parallel environment
 * @param object the table entry for this object type
 * @return 0 on success
 */
int
pe_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         const ocs::tom::ConstElement<ocs::tom::PE> pep, gdi_object_t *object) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   bool dbret;

   dbret = spool_write_object(&answer_list, spool_get_default_context(), pep,
                              pep.get<PE_name>(), SGE_TYPE_PE);
   answer_list_output(&answer_list);

   if (!dbret) {
      answer_list_add_sprintf(alpp, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_PERSISTENCE_WRITE_FAILED_S, pep.get<PE_name>());
   }

   DRETURN(dbret ? 0 : 1);
}

/** @brief Announce a parallel environment change once it is safely spooled
 *
 * The on_success of parallel environments, bound in ocs_gdi_hooks<ocs::tom::PE> (sge_c_gdi.cc).
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param ep the object
 * @param old_ep the object as it was, or an empty handle on add
 * @param object the table entry for this object type
 * @param post what is left for after the last object of the request, unused
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int pe_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::PE> ep,
               const ocs::tom::ConstElement<ocs::tom::PE> old_ep, gdi_object_t *object,
               [[maybe_unused]] ocs_gdi_post_processing *post, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const char *pe_name;

   pe_name = ep.get<PE_name>();

   pe_update_categories(ep, old_ep, packet->gdi_session);

   sge_add_event(0, old_ep ? sgeE_PE_MOD : sgeE_PE_ADD, 0, 0, pe_name, nullptr, nullptr, ep, packet->gdi_session);

   DRETURN(0);
}

/** @brief Delete a parallel environment, unless a queue still references it
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param pep the parallel environment (`PE`)
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @return STATUS_OK on success
 */
int
sge_del_pe(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::ConstElement<ocs::tom::PE> pep,
           ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost) {
   DENTER(TOP_LAYER);

   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   const auto master_pe_list = ocs::DataStore::master_list_rw<SGE_TYPE_PE>();

   if (!pep || !ruser || !rhost) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   if (!pep.has<PE_name>()) {
      ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_MISSINGFIELD_SS, ocs::tom::FieldTraits<PE_name>::info.name,
                   __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   const char *pe = pep.get<PE_name>();
   if (!pe) {
      ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   const auto ep = master_pe_list.find_first<PE_name>(pe);
   if (!ep) {
      ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_SGETEXT_DOESNOTEXIST_SS, object_name, pe);
      DRETURN(STATUS_EEXIST);
   }

   /* 
    * Try to find references in other objects
    */
   {
      ocs::tom::ListPtr<ocs::tom::AN> local_answer_list;

      if (pe_is_referenced(ep, &local_answer_list, master_job_list, master_cqueue_list)) {
         const auto answer = local_answer_list->front();

         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, "denied: %s", answer.get<AN_text>());
         local_answer_list.reset();
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   /* remove host file */
   if (!sge_event_spool(alpp, 0, sgeE_PE_DEL,
                        0, 0, pe, nullptr, nullptr, nullptr, nullptr, nullptr, true, true, packet->gdi_session)) {
      ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_CANTSPOOL_SS, object_name, pe);
      DRETURN(STATUS_EEXIST);
   }

   pe_update_categories(nullptr, ep, packet->gdi_session);

   /* delete found pe element */
   master_pe_list.erase(ep);

   INFO_ANSWER(alpp, STATUS_OK, MSG_SGETEXT_REMOVEDFROMLIST_SSSS, ruser, rhost, pe, object_name);
   DRETURN(STATUS_OK);
}


/** @brief Rebuild every parallel environment's slot booking from the running jobs
 *
 * @param pe_list the parallel environments
 */
void
debit_all_jobs_from_pes(const ocs::tom::List<ocs::tom::PE> pe_list) {
   DENTER(TOP_LAYER);
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   for (const auto pep : pe_list) {
      pe_set_slots_used(pep, 0);
      const char *pe_name = pep.get<PE_name>();
      DPRINTF("debiting from pe %s:\n", pe_name);

      for (const auto jep : master_job_list) {
         // called at startup only, one unit of the startup progress per job and parallel environment (CS-3623)
         ocs_startup_progress_tick();
         if (jep.get<JB_pe>() != nullptr) { /* is job  parallel */
            int slots = 0;
            for (const auto jatep : jep.get<JB_ja_tasks>()) {
               if ((ocs::uti::has_all(jatep.get<JAT_status>(), JRUNNING) ||      /* is job running  */
                    ocs::uti::has_all(jatep.get<JAT_status>(), JTRANSFERING)) && /* or transfering  */
                   !sge_strnullcmp(pe_name, jatep.get<JAT_granted_pe>())) {/* this pe         */
                  slots += sge_granted_slots(jatep.get<JAT_granted_destin_identifier_list>());
               }
            }
            pe_debit_slots(pep, slots, jep.get<JB_job_number>());
         }
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Add the names of the usersets of a PE's user_lists and xuser_lists to a list, each once
 *
 * @param pe the PE (PE)
 * @param acl the list of userset references (US), created when it is empty and a name is added
 */
static void
ocs_pe_collect_usersets(const ocs::tom::ConstElement<ocs::tom::PE> pe, ocs::tom::ListPtr<ocs::tom::US> &acl) {
   DENTER(TOP_LAYER);

   for (const auto user_list : {pe.get<PE_user_list>(), pe.get<PE_xuser_list>()}) {
      for (const auto ep : user_list) {
         const char *u = ep.get<US_name>();
         if (!acl) {
            acl = ocs::tom::ListPtr<ocs::tom::US>::create("");
         }
         if (!acl->find_first<US_name>(u)) {
            acl->emplace_back<US_name>(u);
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Diff old/new PE usersets
 *
 * A diff new/old is made regarding PE acl/xacl.
 * Userset references are returned in new_acl/old_acl.
 * Names in both lists are removed from both; a list that becomes empty then is freed, as lDiffListStr() did.
 *
 * @param new_pe New PE (PE), or an empty handle
 * @param old_pe Old PE (PE), or an empty handle
 * @param new_acl New userset references (US), or nullptr
 * @param old_acl Old userset references (US), or nullptr
 *
 * @note MT-NOTE: pe_diff_usersets() is not MT safe
 */
void
pe_diff_usersets(const ocs::tom::ConstElement<ocs::tom::PE> new_pe, const ocs::tom::ConstElement<ocs::tom::PE> old_pe,
                 ocs::tom::ListPtr<ocs::tom::US> *new_acl, ocs::tom::ListPtr<ocs::tom::US> *old_acl) {
   DENTER(TOP_LAYER);

   if (old_pe && old_acl) {
      ocs_pe_collect_usersets(old_pe, *old_acl);
   }

   if (new_pe && new_acl) {
      ocs_pe_collect_usersets(new_pe, *new_acl);
   }

   if (new_acl != nullptr && old_acl != nullptr && *new_acl && *old_acl) {
      const std::size_t new_size = (*new_acl)->size();
      (*new_acl)->remove_common<US_name>(**old_acl);
      if ((*new_acl)->size() != new_size) {
         // lDiffListStr() freed a list that a removal emptied
         if ((*new_acl)->empty()) {
            new_acl->reset();
         }
         if ((*old_acl)->empty()) {
            old_acl->reset();
         }
      }
   }

   DRETURN_VOID;
}



/**
 * @brief Update categories wrts userset
 *
 * The userset information wrts categories is updated based
 *  on new/old PE configuration and events are sent upon changes.
 *
 * @param new_pe New PE (PE), or an empty handle
 * @param old_pe Old PE (PE), or an empty handle
 * @param gdi_session the GDI session of the request, for the events
 *
 * @note MT-NOTE: pe_update_categories() is not MT safe
 */
static void
pe_update_categories(const ocs::tom::ConstElement<ocs::tom::PE> new_pe,
                     const ocs::tom::ConstElement<ocs::tom::PE> old_pe, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::US> old_lp;
   ocs::tom::ListPtr<ocs::tom::US> new_lp;

   pe_diff_usersets(new_pe, old_pe, &new_lp, &old_lp);
   userset_update_categories(*new_lp, *old_lp, gdi_session);

   DRETURN_VOID;
}
