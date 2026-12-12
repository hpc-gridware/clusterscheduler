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
 * @brief Rendering and verifying event and event client objects
 *
 * @see sge_event.h
 */

#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "comm/cl_communication.h" 

#include "tom/ocs_Types.h"

#include "sgeobj/sge_job.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_pack.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_EVS.h"
#include "sgeobj/tom/ocs_tom_STN.h"

#include "msg_common.h"

/**
 * @brief Append the text of an event, for logging and for `qconf -secl`
 *
 * @param out the string to append to; its content is kept
 * @param event the event to render
 * @return @p out
 *
 * @note MT-NOTE: ocs_event_text_append() is MT safe
 *
 * @see @ref evc
 */
std::string &
ocs_event_text_append(std::string &out, const ocs::tom::ConstElement<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);
   int n=0;

   const uint32_t number = event.get<ET_number>();
   const uint32_t type = event.get<ET_type>();
   const uint32_t intkey = event.get<ET_intkey>();
   const uint32_t intkey2 = event.get<ET_intkey2>();
   // the keys are printed with %s, so a missing key keeps the text glibc printed for a nullptr
   const char *strkey = event.get<ET_strkey>() != nullptr ? event.get<ET_strkey>() : "(null)";
   const char *strkey2 = event.get<ET_strkey2>() != nullptr ? event.get<ET_strkey2>() : "(null)";
   // the pe task id of the job events, nullptr if there is none
   const char *pe_task_id = event.get<ET_strkey>();
   // the objects of the event; their type depends on the event type, so the list is untyped
   const ocs::tom::ConstRawList lp = event.get<ET_new_version>();
   n = static_cast<int>(lp.size());

   switch (type) {

   /* -------------------- */

   /* -------------------- */
   case sgeE_CALENDAR_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "CALENDAR", n);
      break;
   case sgeE_CALENDAR_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "CALENDAR", strkey);
      break;
   case sgeE_CALENDAR_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "CALENDAR", strkey);
      break;
   case sgeE_CALENDAR_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "CALENDAR", strkey);
      break;

   /* -------------------- */
   case sgeE_CKPT_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI,  number, "CKPT", n);
      break;
   case sgeE_CKPT_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "CKPT", strkey);
      break;
   case sgeE_CKPT_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "CKPT", strkey);
      break;
   case sgeE_CKPT_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "CKPT", strkey);
      break;

   /* -------------------- */
   case sgeE_CONFIG_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "CONFIG", n);
      break;
   case sgeE_CONFIG_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "CONFIG", strkey);
      break;
   case sgeE_CONFIG_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "CONFIG", strkey);
      break;
   case sgeE_CONFIG_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "CONFIG", strkey);
      break;

   /* -------------------- */
   case sgeE_EXECHOST_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "EXECHOST", n);
      break;
   case sgeE_EXECHOST_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "EXECHOST", strkey);
      break;
   case sgeE_EXECHOST_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "EXECHOST", strkey);
      break;
   case sgeE_EXECHOST_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "EXECHOST", strkey);
      break;

   /* -------------------- */
   case sgeE_JATASK_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "JATASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JATASK_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "JATASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JATASK_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "JATASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;

   /* -------------------- */
   case sgeE_PETASK_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "PETASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_PETASK_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "PETASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
#if 0      
   /* JG: we'll have it soon ;-) */
   case sgeE_PETASK_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "PETASK",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
#endif

   /* -------------------- */
   case sgeE_JOB_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "JOB", n);
      break;
   case sgeE_JOB_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "JOB",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "JOB",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "JOB",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_USAGE:
      ocs::uti::sprintf_append(out, MSG_EVENT_JOBXUSAGE_US, 
         number, ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_FINAL_USAGE:
      ocs::uti::sprintf_append(out, MSG_EVENT_JOBXFINALUSAGE_US, 
         number, ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;

   case sgeE_JOB_FINISH:
      ocs::uti::sprintf_append(out, MSG_EVENT_JOBXFINISH_US, 
         number, ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;

   /* -------------------- */
   case sgeE_JOB_SCHEDD_INFO_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "JOB_SCHEDD_INFO", n);
      break;
   case sgeE_JOB_SCHEDD_INFO_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "JOB_SCHEDD_INFO",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_SCHEDD_INFO_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "JOB_SCHEDD_INFO",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_SCHEDD_INFO_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "JOB_SCHEDD_INFO",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;

   /* -------------------- */
   case sgeE_NEW_SHARETREE:
      {
         // a sharetree event carries the tree, STN
         const ocs::tom::ConstList<ocs::tom::STN> tree(lp);
         ocs::uti::sprintf_append(out, MSG_EVENT_SHARETREEXNODESYLEAFS_UII, number,
            tree.count_nodes<STN_children>(),
            tree.count_leaves<STN_children>());
      }
      break;

   /* -------------------- */
   case sgeE_PE_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "PE", n);
      break;
   case sgeE_PE_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "PE", strkey);
      break;
   case sgeE_PE_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "PE", strkey);
      break;
   case sgeE_PE_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "PE", strkey);
      break;

   /* -------------------- */
   case sgeE_PROJECT_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "PROJECT", n);
      break;
   case sgeE_PROJECT_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "PROJECT", strkey);
      break;
   case sgeE_PROJECT_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "PROJECT", strkey);
      break;
   case sgeE_PROJECT_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "PROJECT", strkey);
      break;

   /* -------------------- */
   case sgeE_QMASTER_GOES_DOWN:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "QMASTER GOES DOWN");
      break;

   /* -------------------- */
   case sgeE_ACK_TIMEOUT:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "ACK TIMEOUT");
      break;

   /* -------------------- */
   case sgeE_CQUEUE_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "CLUSTER QUEUE", n);
      break;
   case sgeE_CQUEUE_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "CLUSTER QUEUE", strkey);
      break;
   case sgeE_CQUEUE_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "CLUSTER QUEUE", strkey);
      break;
   case sgeE_CQUEUE_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "CLUSTER QUEUE", strkey);
      break;

   /* -------------------- */
   case sgeE_QINSTANCE_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDQINSTANCE_USS, number, strkey, strkey2);
      break;
   case sgeE_QINSTANCE_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELQINSTANCE_USS, number, strkey, strkey2);
      break;
   case sgeE_QINSTANCE_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODQINSTANCE_USS, number, strkey, strkey2);
      break;
   case sgeE_QINSTANCE_USOS:
      ocs::uti::sprintf_append(out, MSG_EVENT_UNSUSPENDQUEUEXONSUBORDINATE_US, number, strkey);
      break;
   case sgeE_QINSTANCE_SOS:
      ocs::uti::sprintf_append(out, MSG_EVENT_SUSPENDQUEUEXONSUBORDINATE_US, number, strkey);
      break;

   /* -------------------- */
   case sgeE_SCHED_CONF:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "SCHEDULER CONFIG");
      break;

   /* -------------------- */
   case sgeE_SCHEDDMONITOR:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "TRIGGER SCHEDULER MONITORING");
      break;

   /* -------------------- */
   case sgeE_SHUTDOWN:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "SHUTDOWN");
      break;

   /* -------------------- */

   /* -------------------- */
   case sgeE_USER_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "USER", n);
      break;
   case sgeE_USER_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "USER", strkey);
      break;
   case sgeE_USER_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "USER", strkey);
      break;
   case sgeE_USER_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "USER", strkey);
      break;

   /* -------------------- */
   case sgeE_USERSET_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "USER SET", n);
      break;
   case sgeE_USERSET_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "USER SET", strkey);
      break;
   case sgeE_USERSET_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "USER SET", strkey);
      break;
   case sgeE_USERSET_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "USER SET", strkey);
      break;

   /* -------------------- */
   case sgeE_HGROUP_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "HOST GROUP", n);
      break;
   case sgeE_HGROUP_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "HOST GROUP", strkey);
      break;
   case sgeE_HGROUP_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "HOST GROUP", strkey);
      break;
   case sgeE_HGROUP_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "HOST GROUP", strkey);
      break;

   /* -------------------- */
   case sgeE_CENTRY_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "COMPLEX ENTRY", n);
      break;
   case sgeE_CENTRY_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "COMPLEX ENTRY", strkey);
      break;
   case sgeE_CENTRY_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "COMPLEX ENTRY", strkey);
      break;
   case sgeE_CENTRY_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "COMPLEX ENTRY", strkey);
      break;

   /* -------------------- */
   case sgeE_RQS_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "RESOURCE QUOTA", n);
      break;
   case sgeE_RQS_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "RESOURCE QUOTA", strkey);
      break;
   case sgeE_RQS_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "RESOURCE QUOTA", strkey);
      break;
   case sgeE_RQS_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "RESOURCE QUOTA", strkey);
      break;

   /* -------------------- */
   case sgeE_AR_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "ADVANCE RESERVATION", n);
      break;
   case sgeE_AR_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USU, number, "ADVANCE RESERVATION", intkey);
      break;
   case sgeE_AR_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USU, number, "ADVANCE RESERVATION", intkey);
      break;
   case sgeE_AR_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USU, number, "ADVANCE RESERVATION", intkey);
      break;

   /* -------------------- */
   case sgeE_CATEGORY_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "CATEGORY", n);
      break;
   case sgeE_CATEGORY_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USU, number, "CATEGORY", intkey);
      break;
   case sgeE_CATEGORY_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USU, number, "CATEGORY", intkey);
      break;
   case sgeE_CATEGORY_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USU, number, "CATEGORY", intkey);
      break;

   /* -------------------- */
   case sgeE_RL_LIST:
      ocs::uti::sprintf_append(out, MSG_EVENT_OBJECTLISTXELEMENTS_USI, number, "ROLE", n);
      break;
   case sgeE_RL_ADD:
      ocs::uti::sprintf_append(out, MSG_EVENT_ADDOBJECTX_USS, number, "ROLE", strkey);
      break;
   case sgeE_RL_DEL:
      ocs::uti::sprintf_append(out, MSG_EVENT_DELOBJECTX_USS, number, "ROLE", strkey);
      break;
   case sgeE_RL_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "ROLE", strkey);
      break;

   /* -------------------- */
   case sgeE_JOB_URGENCY_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "JOB_URGENCY",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;
   case sgeE_JOB_TICKETS_MOD:
      ocs::uti::sprintf_append(out, MSG_EVENT_MODOBJECTX_USS, number, "JOB_TICKETS",
                               ocs_job_id_string(intkey, intkey2, pe_task_id).c_str());
      break;

   /* -------------------- */
   default:
      ocs::uti::sprintf_append(out, MSG_EVENT_MESSAGE_US, number, "????????");
      break;
   }

   out.append(" (# ");
   ocs::uti::append_number(out, event.get<ET_unique_id>());
   out.push_back(')');

   DRETURN(out);
}

/**
 * @brief The text of an event, for logging and for `qconf -secl`
 *
 * A thin wrapper of ocs_event_text_append(); never keep a c_str() of the result.
 *
 * @param event the event to render
 * @return the text
 *
 * @note MT-NOTE: ocs_event_text() is MT safe
 */
std::string
ocs_event_text(const ocs::tom::ConstElement<ocs::tom::ET> event) {
   std::string out;
   ocs_event_text_append(out, event);
   return out;
}

/**
 * @brief Write the text of an event into a dstring, a bridge over ocs_event_text_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param event the event to render
 * @param[out] buffer receives the text, overwritten
 * @return the text of @p buffer
 */
const char *event_text(const ocs::tom::ConstElement<ocs::tom::ET> event, dstring *buffer) {
   std::string text;
   return sge_dstring_copy_string(buffer, ocs_event_text_append(text, event).c_str());
}


/**
 * @brief Verify the subscription list of an event client
 *
 * Every subscribed event id has to be valid, and the packed filter (EVS_where) and field selection (EVS_what) of
 * an entry have to unpack (CS-3361); the event master would otherwise deliver the event without the filter.
 *
 * @param event_client the event client registration
 * @param[out] answer_list receives the reason it was rejected
 * @param d_time the event delivery interval, unused
 * @return true when every subscribed event id is valid and every filter and selection unpacks
 */
static bool event_client_verify_subscription(const ocs::tom::ConstElement<ocs::tom::EV> event_client,
                                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                             [[maybe_unused]] const int d_time) {
   DENTER(TOP_LAYER);
   bool ret = true;

   for (const auto ep : event_client.get<EV_subscribed>()) {
      const uint32_t id = ep.get<EVS_id>();
      if (id <= sgeE_ALL_EVENTS || id >= sgeE_EVENTSIZE) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_EVENT_INVALIDEVENT);
         ret = false;
         break;
      }
      ocs::tom::WhereData *where = nullptr;
      ocs::tom::WhatData *what = nullptr;
      const bool where_ok = !ep.get<EVS_where>() || ocs_where_from_elem(ep.get<EVS_where>(), &where);
      const bool what_ok = !ep.get<EVS_what>() || ocs_what_from_elem(ep.get<EVS_what>(), &what);
      // only unpacked to check them, the event master unpacks them again when it builds the subscription
      const ocs::tom::RawWherePtr where_owner(where);
      const ocs::tom::RawWhatPtr what_owner(what);
      if (!where_ok || !what_ok) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_EVENT_INVALIDFILTER_U, id);
         ret = false;
         break;
      }
   }

   DRETURN(ret);
}

/**
 * @brief Verify an event client object
 *
 * Verifies, if an incoming event client object (new event client registration
 * through a GDI_ADD operation or event client modification through GDI_MOD
 * operation is correct.
 * We do the following verifications:
 *    - EV_id correct:
 *       - add request usually may only request dynamic event client id,
 *         if a special id is requested, we must be on local host and be
 *         admin user or root.
 *    - EV_name (valid string, limited length)
 *    - EV_d_time (valid delivery interval)
 *    - EV_subscribed (valid subscription list)
 *    - EV_busy_handling (valid busy handling)
 *    - EV_session (valid string, limited length)
 * No verification will be done
 *    - EV_host (is always overwritten by qmaster code)
 *    - EV_commproc (comes from commlib)
 *    - EV_commid (comes from commlib)
 *    - EV_uid (is always overwritten  by qmaster code)
 *    - EV_last_heard_from (only used by qmaster)
 *    - EV_last_send_time (only used by qmaster)
 *    - EV_next_send_time (only used by qmaster)
 *    - EV_sub_array (only used by qmaster)
 *    - EV_closing_time (only used by qmaster)
 *    - EV_changed (?)
 *    - EV_next_number (?)
 *    - EV_state (?)
 *
 * @param event_client the registration to verify
 * @param[out] answer_list receives the reason it was rejected
 * @param add is this an add request (or mod)?
 *
 * @return true when the registration is acceptable
 *
 * @note MT-NOTE: event_client_verify() is MT safe
 */
bool event_client_verify(const ocs::tom::ConstElement<ocs::tom::EV> event_client,
                         ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const bool add) {
   DENTER(TOP_LAYER);

   bool ret = true;
   const char *str;
   u_long d_time = 0;
  
   if (!event_client) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_NULLELEMENTPASSEDTO_S, __func__);
      DTRACE;
      ret = false;
   }

#if 1
   if (ret) {
      if (!object_verify_structure(event_client, ocs::tom::EV::descriptor.e)) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_OBJECT_STRUCTURE_ERROR);
         DTRACE;
         ret = false;
      }
   }
#endif   

   if (ret) {
      /* get the event delivery time - we'll need it in later checks */
      d_time = event_client.get<EV_d_time>();

      /* 
       * EV_name has to be a valid string.
       * TODO: Is verify_str_key too restrictive? Does drmaa allow to set the name?
       */
      str = event_client.get<EV_name>();
      if (str == nullptr ||
         verify_str_key(
            answer_list, str, MAX_VERIFY_STRING,
            ocs::tom::FieldTraits<EV_name>::info.name, KEY_TABLE) != STATUS_OK) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_EVENT_INVALIDNAME);
         DTRACE;
         ret = false;
         DPRINTF("EV name false\n");
      }
   }

   /* 
    * Verify the EV_id:
    * Add requests may only contain EV_ID_ANY or a special id.
    * If a special id is requested, it must come from admin/root
    */
   if (ret) {
#if 1      
      /* TODO: jgdi does not work with the check fix needed */
      uint32_t id = event_client.get<EV_id>();
      if (add && id >= EV_ID_FIRST_DYNAMIC) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_EVENT_INVALIDID);
         DTRACE;
         ret = false;
         DPRINTF("EV_id false: " sge_u32 "\n", id);
      }
#endif
   }

   /* Event delivery time may not be gt commlib timeout */
   if (ret) {
      if (d_time < 1 || d_time > CL_DEFINE_CLIENT_CONNECTION_LIFETIME-5) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_EVENT_INVALIDDTIME_II, d_time,
                                 CL_DEFINE_CLIENT_CONNECTION_LIFETIME-5);
         ret = false;
         DPRINTF("d_time false\n");
      }
   }

   /* subscription */
   if (ret) {
      ret = event_client_verify_subscription(event_client, answer_list, (int)d_time);
   }

   /* busy handling comes from an enum with defined set of values */
   if (ret) {
      uint32_t busy = event_client.get<EV_busy_handling>();
      if (busy != EV_BUSY_NO_HANDLING && busy != EV_BUSY_UNTIL_ACK &&
          busy != EV_BUSY_UNTIL_RELEASED) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_EVENT_INVALIDBUSYHANDLING);
         ret = false;
      }
   }

   /* verify session key. TODO: verify_str_key too restrictive? */
   if (ret) {
      const char *session = event_client.get<EV_session>();
      if (session != nullptr) {
         if (verify_str_key(
         answer_list, session, MAX_VERIFY_STRING,
         "session key", KEY_TABLE) != STATUS_OK) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_EVENT_INVALIDSESSIONKEY);
            ret = false;
         }
      }
   }

   /* disallow an EV_update_function from event_client request */
   if (ret) {
      if (event_client.get<EV_update_function>() != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_EVENT_INVALIDUPDATEFUNCTION);
         ret = false;
      }
   }

   DRETURN(ret);
}

/**
 * @brief Parse the text form of an event client id, as `qconf -kec` and DRMAA send it
 *
 * The id is a decimal number from 0 to INT_MAX and nothing else, see the declaration.
 *
 * @param text the id as text, may be nullptr
 * @param[out] id receives the id; unchanged if @p text is no id
 * @return true if @p text is exactly one decimal number from 0 to INT_MAX
 *
 * @note MT-NOTE: ocs_event_client_id_parse() is MT safe
 */
bool
ocs_event_client_id_parse(const char *text, int &id) {
   // strict (CS-3465): decimal only, a rest, a negative number and an overflow are errors; strtol(text, nullptr, 0)
   // read "010" as 8, "0x10" as 16, "12x" as 12, "-5" as the unknown client 4294967291 and "abc", "" or
   // "4294967296" as 0, which is EV_ID_ANY: a manager shut down every dynamic event client with it
   if (int parsed = 0; text != nullptr && ocs::uti::parse_number(text, parsed) && parsed >= 0) {
      id = parsed;
      return true;
   }
   return false;
}
