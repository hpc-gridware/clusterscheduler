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
 *  Copyright: 2003 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include "sge_qmaster_process_message.h"

#include <cstring>
#include <unistd.h>

#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_Session.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_ack.h"
#include "sgeobj/ocs_Version.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_RequestLimits.h"
#include "sgeobj/sge_manop.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/cull/sge_all_listsL.h"

#include "cull/cull.h"
#include "cull/cull_parse.h"
#include "cull/cull_whatP.h"
#include "cull/cull_whereP.h"

#include "gdi/ocs_gdi_ClientServerBase.h"
#include "gdi/ocs_gdi_security.h"

#include "comm/commlib.h"

#include "spool/sge_spooling.h"

#include "evm/sge_event_master.h"

#include "sge_c_gdi.h"
#include "msg_qmaster.h"
#include "msg_common.h"
#include "msg_daemons_common.h"
#include "ocs_Bootstrap.h"


static void
do_gdi_packet(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor);

static void
do_report_request(ocs::gdi::ClientServerBase::struct_msg_t *, monitoring_t *monitor);

static void
do_event_client_exit(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor);

static void
sge_c_job_ack(const char *host, const char *commproc, u_long32 ack_tag, u_long32 ack_ulong,
              u_long32 ack_ulong2, const char *ack_str, monitoring_t *monitor);

/*
 * Prevent these functions made inline by compiler. This is
 * necessary for Solaris 10 dtrace pid provider to work.
 */
#ifdef SOLARIS
#pragma no_inline(do_gdi_packet, do_c_ack, do_report_request)
#endif

/**
 * @brief Stores a packet in a request queue for further processing by a different thread
 *
 * @param message The message containing the data required to create a packet/task
 * @param data_list The list containing the request data (GDI objects/Report or ACK data)
 * @param type The type of the packet
 */
static void
ocs_store_packet(const ocs::gdi::ClientServerBase::struct_msg_t *message, lList *data_list, gdi_packet_request_type_t type) {
   // create a GDI packet to transport the list to a thread that is able to handle it
   ocs::gdi::Packet *packet = new ocs::gdi::Packet();
   sge_strlcpy(packet->host, message->snd_host, sizeof(packet->host));
   sge_strlcpy(packet->ip, message->snd_ip, sizeof(packet->ip));
   sge_strlcpy(packet->commproc, message->snd_name, sizeof(packet->commproc));
   packet->commproc_id = message->snd_id;
   packet->response_id = message->request_mid;
   packet->is_intern_request = false;
   packet->request_type = type;
   packet->gdi_session = ocs::SessionManager::GDI_SESSION_NONE;

   // Append a pseudo GDI task
   auto task = new ocs::gdi::Task(ocs::gdi::Target::NO_TARGET, ocs::gdi::Command::SGE_GDI_NONE, ocs::gdi::SubCommand::SGE_GDI_SUB_NONE,
                                &data_list, nullptr, nullptr, nullptr, false);
   packet->append_task(task);

   // Put the packet into the task queue so that workers can handle it
   sge_tq_store_notify(GlobalRequestQueue, SGE_TQ_GDI_PACKET, packet);
}

/**
 * @brief Handles an incoming ACK request.
 *
 * After validation of the sender, the ACK request is stored in the task queue for further processing by a worker thread.
 *
 * @param message The message containing the ACK request
 * @param monitor The monitoring object
 */
static void
do_c_ack_request(ocs::gdi::ClientServerBase::struct_msg_t *message, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // in case of Munge authentication: re-resolve and check user and groups
   // @todo we do not really use the re-resolved information yet, still would drop messages with fake content
   //       but e.g. for event client ack we should pass the user information to the event master
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&message->buf, false, true, false)) {
         DRETURN_VOID;
      }
   }

   while (pb_unused(&(message->buf)) > 0) {
      lListElem *ack = nullptr;

      // get the ACK element
      if (cull_unpack_elem(&message->buf, &ack, nullptr)) {
         ERROR("failed unpacking ACK");
         DRETURN_VOID;
      }

      // check the tag and the sender
      u_long32 ack_tag = lGetUlong(ack, ACK_type);
      if (ack_tag == ACK_SIGJOB || ack_tag == ACK_SIGQUEUE) {
         if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
            // messages needs to come from execd running as same admin user or root
            if (message->buf.uid != component_get_uid() && message->buf.uid != 0) {
               ERROR(MSG_MESSAGE_FROM_DAEMON_WRONG_UID_SSUU, message->snd_host, message->snd_name, message->buf.uid, component_get_uid());
               lFreeElem(&ack);
               DRETURN_VOID;
            }
         }
#if defined(SECURE)
         // accept only ack requests from admin or root
         const char *admin_user = bootstrap_get_admin_user();
         const char *component = component_get_component_name();
         if (!sge_security_verify_unique_identifier(true, admin_user, component, 0,
                                                    message->snd_host, message->snd_name, message->snd_id)) {
            ERROR("ACK request from unexpected sender");
            lFreeElem(&ack);
            DRETURN_VOID;
         }
#endif
      } else if (ack_tag == ACK_EVENT_DELIVERY) {
         // the event master thread checks that the event client belongs to the sender,
         // see sge_handle_event_ack_of_user()
         ;
      } else {
         // unknown tag
         ERROR(MSG_COM_UNKNOWN_TAG, ack_tag);
         lFreeElem(&ack);
         DRETURN_VOID;
      }

      // store the request for a handling thread
      if (ack_tag == ACK_EVENT_DELIVERY) {
         // event ACKs are handled in the event master thread
         // sge_handle_event_ack stores them into the event master message queue
         u_long32 ack_ulong = lGetUlong(ack, ACK_id);
         u_long32 ack_ulong2 = lGetUlong(ack, ACK_id2);
         sge_handle_event_ack_of_user(ack_ulong2, (ev_event) ack_ulong, message->buf.uid);
         lFreeElem(&ack);
      } else {
         // sge_c_ack() will be called by the worker thread to execute the ACK request stored here
         lList *ack_list = lCreateList("ACK list", lGetElemDescr(ack));
         lAppendElem(ack_list, ack);
         ocs_store_packet(message, ack_list, PACKET_ACK_REQUEST);
      }
   }
}


/****** qmaster/sge_qmaster_process_message/sge_qmaster_process_message() ******
*  NAME
*     sge_qmaster_process_message() -- Entry point for qmaster message handling
*
*  SYNOPSIS
*     void* sge_qmaster_process_message(void *anArg)
*
*  FUNCTION
*     Get a pending message. Handle message based on message tag.
*
*  INPUTS
*     void *anArg - none
*
*  RESULT
*     void* - none
*
*  NOTES
*     MT-NOTE: thread safety needs to be verified!
*     MT-NOTE:
*     MT-NOTE: This function should only be used as a 'thread function'
*
*******************************************************************************/
void
sge_qmaster_process_message(monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   int res;
   ocs::gdi::ClientServerBase::struct_msg_t msg{};

   /*
    * INFO (CR)
    *
    * The not synchron sge_get_any_request() call will not raise cpu usage to 100%
    * because sge_get_any_request() is doing a cl_commlib_trigger() which will
    * return after the timeout specified at cl_com_create_handle() call in prepare_enroll()
    * which is set to 1 second. A synchron receive would result in an unnecessary qmaster shutdown
    * timeout (synchron receive timeout) when no messages are there to read.
    *
    */

   MONITOR_IDLE_TIME((

      res = ocs::gdi::ClientServerBase::sge_gdi_get_any_request(msg.snd_host, msg.snd_name,
                                                            &msg.snd_id, &msg.buf, &msg.tag, 1, 0, &msg.request_mid,
                                                            msg.snd_ip)

                     ), monitor, mconf_get_monitoring_options());

   MONITOR_MESSAGES(monitor);

   if (res == CL_RETVAL_OK) {
      switch (msg.tag) {
         case ocs::gdi::ClientServerBase::TAG_GDI_REQUEST:
            MONITOR_INC_GDI(monitor);
            do_gdi_packet(&msg, monitor);
            break;
         case ocs::gdi::ClientServerBase::TAG_ACK_REQUEST:
            MONITOR_INC_ACK(monitor);
            do_c_ack_request(&msg, monitor);
            break;
         case ocs::gdi::ClientServerBase::TAG_EVENT_CLIENT_EXIT:
            MONITOR_INC_ECE(monitor);
            do_event_client_exit(&msg, monitor);
            break;
         case ocs::gdi::ClientServerBase::TAG_REPORT_REQUEST:
            MONITOR_INC_REP(monitor);
            do_report_request(&msg, monitor);
            break;
         default:
            DPRINTF("***** UNKNOWN TAG TYPE %d\n", msg.tag);
      }
      clear_packbuffer(&(msg.buf));
   }

   DRETURN_VOID;
} /**
 * @brief The object type of the target of a request task (CS-3125)
 *
 * The type of the table entry of the target, or for the targets without
 * generic handling the one type their objects have, else the type of the
 * master list of the target (job scheduling info, categories).
 *
 * @param task the request task
 * @return the full descriptor of the type, or nullptr when the target has no fixed object type
 */
static const lDescr *
ocs_request_object_type(const ocs::gdi::Task *task) {
   DENTER(TOP_LAYER);
   const gdi_object_t *object = get_gdi_object(task->target);
   if (object != nullptr && object->type != nullptr) {
      DRETURN(object->type);
   }
   // targets without generic handling, whose objects still have one type
   switch (task->target) {
      case ocs::gdi::Target::SGE_JB_LIST:    DRETURN(JB_Type);
      case ocs::gdi::Target::SGE_EV_LIST:    DRETURN(EV_Type);
      case ocs::gdi::Target::SGE_CONF_LIST:  DRETURN(CONF_Type);
      case ocs::gdi::Target::SGE_SC_LIST:    DRETURN(SC_Type);
      case ocs::gdi::Target::SGE_STN_LIST:   DRETURN(STN_Type);
      case ocs::gdi::Target::SGE_ORDER_LIST: DRETURN(OR_Type);
      default:                               break;
   }
   if (object != nullptr && object->list_type != SGE_TYPE_NONE) {
      DRETURN(object_type_get_descr(object->list_type));
   }
   DRETURN(nullptr);
}

/**
 * @brief Whether a condition fits a type: every field it compares is the field of the type at the position the
 *        condition names, with the type the condition compares (CS-3125)
 *
 * lCompare() reads the field at the position the condition carries and
 * aborts the process if the field has another type there, and the position is
 * not checked against the length of the descriptor, so position, field and
 * type are checked, not only the field. A condition on the elements of a list
 * field is checked against the sub-type the field declares; one without a
 * declared sub-type is not looked into.
 *
 * @param cp the condition, or nullptr
 * @param descr the full descriptor of the type
 * @return true if the condition fits or is nullptr
 */
static bool
ocs_request_where_fits(const lCondition *cp, const lDescr *descr) {
   DENTER(TOP_LAYER);
   if (cp == nullptr) {
      DRETURN(true);
   }
   switch (cp->op) {
      case AND:
      case OR:
         DRETURN(ocs_request_where_fits(cp->operand.log.first, descr) &&
                 ocs_request_where_fits(cp->operand.log.second, descr));
      case NEG:
         DRETURN(ocs_request_where_fits(cp->operand.log.first, descr));
      case SUBSCOPE:
      case EQUAL:
      case NOT_EQUAL:
      case LOWER_EQUAL:
      case LOWER:
      case GREATER_EQUAL:
      case GREATER:
      case BITMASK:
      case STRCASECMP:
      case PATTERNCMP:
      case HOSTNAMECMP: {
         const int pos = cp->operand.cmp.pos;
         const int type = mt_get_type(cp->operand.cmp.mt);
         if (pos < 0 || pos >= lCountDescr(descr) || descr[pos].nm != cp->operand.cmp.nm ||
             mt_get_type(descr[pos].mt) != type) {
            DRETURN(false);
         }
         if (type == lListT) {
            // a condition on the elements of the sub-list
            const lDescr *sub_type = object_get_subtype(cp->operand.cmp.nm);
            DRETURN(sub_type == nullptr || ocs_request_where_fits(cp->operand.cmp.val.cp, sub_type));
         }
         DRETURN(true);
      }
      default:
         DRETURN(false);
   }
}

/**
 * @brief Whether a selection of fields fits a type, the selections of its sub-lists and sub-objects included
 *        (CS-3125)
 *
 * Every selected field must be the field of the type at the position the
 * selection names, with the type the selection names; lPartialDescr() reads
 * the descriptor at that position before it checks it. A nested selection is
 * allowed on a list or object field only and is checked against the sub-type
 * the field declares; one for a field without a declared sub-type is not
 * looked into.
 *
 * @param enp the selection, or nullptr
 * @param descr the full descriptor of the type
 * @return true if the selection fits or is nullptr
 */
static bool
ocs_request_what_fits(const lEnumeration *enp, const lDescr *descr) {
   DENTER(TOP_LAYER);
   if (enp == nullptr) {
      DRETURN(true);
   }
   if (enp[0].pos == WHAT_ALL || enp[0].pos == WHAT_NONE) {
      DRETURN(true);
   }
   const int n = lCountDescr(descr);
   for (int i = 0; mt_get_type(enp[i].mt) != lEndT; i++) {
      const int pos = enp[i].pos;
      if (pos < 0 || pos >= n || descr[pos].nm != enp[i].nm ||
          mt_get_type(descr[pos].mt) != mt_get_type(enp[i].mt)) {
         DRETURN(false);
      }
      if (enp[i].ep != nullptr) {
         const int type = mt_get_type(descr[pos].mt);
         if (type != lListT && type != lObjectT) {
            DRETURN(false);
         }
         const lDescr *sub_type = object_get_subtype(enp[i].nm);
         if (sub_type != nullptr && !ocs_request_what_fits(enp[i].ep, sub_type)) {
            DRETURN(false);
         }
      }
   }
   DRETURN(true);
}

/**
 * @brief Whether the condition and the selection of fields of a request task fit the object type of its target,
 *        or are absent (CS-3125)
 *
 * qmaster selects with them from the master list of the target, in the
 * listener, worker or reader thread or straight into the answer when it packs
 * it. Both come from the client: a condition of another type made lCompare()
 * abort qmaster. A target without a fixed object type does not select with
 * them; they are not checked then.
 *
 * @param task the request task
 * @return true if both fit the object type of the target, are absent, or the target has no fixed object type
 */
static bool
ocs_request_selection_is_well_typed(const ocs::gdi::Task *task) {
   DENTER(TOP_LAYER);
   if (task->condition == nullptr && task->enumeration == nullptr) {
      DRETURN(true);
   }
   const lDescr *object_type = ocs_request_object_type(task);
   if (object_type == nullptr) {
      DRETURN(true);
   }
   DRETURN(ocs_request_where_fits(task->condition, object_type) &&
           ocs_request_what_fits(task->enumeration, object_type));
}

/* sge_qmaster_process_message */

ocs::DataStore::Id
get_most_restrictive_datastore(ocs::DataStore::Id type1, ocs::DataStore::Id type2) {
   if (type1 == type2) {
      return type1;
   } else if ((type1 == ocs::DataStore::LISTENER && type2 == ocs::DataStore::READER) || (type1 == ocs::DataStore::READER && type2 == ocs::DataStore::LISTENER)) {
      return ocs::DataStore::READER;
   } else {
      return ocs::DataStore::GLOBAL;
   }
}

static ocs::DataStore::Id
get_gdi_executor_ds(ocs::gdi::Packet *packet) {
   DENTER(TOP_LAYER);

   // Usually the request type defines which DS to be used but there are some exceptions where the global ds
   // is enforced:
   // - Internal GDI requests
   // - DRMAA requests if automatic sessions are disabled (because DRMAA 1 must have a concise view on the data
   //   otherwise the lib will fail).
   // - Execd requests if secondary DS are disabled for execd (only for test purpose)
   if (packet->is_intern_request) {
      // Internal GDI requests will always be executed with access to the GLOBAL data store
      DRETURN(ocs::DataStore::GLOBAL);
   } else if (strcmp(packet->commproc, prognames[DRMAA]) == 0) {
      // DRMAA-requests will only be handled by reader if automatic sessions are enabled
      if (mconf_get_disable_automatic_session()) {
         DRETURN(ocs::DataStore::GLOBAL);
      }
   } else if (strcmp(packet->commproc, prognames[EXECD]) == 0 && mconf_get_disable_secondary_ds_execd()) {
      // request coming from execd should be handled with global DS if secondary DS are disabled for execd
      DRETURN(ocs::DataStore::GLOBAL);
   }

   // check the tasks
   //
   // Assume that the Listener DS is sufficient for the request. Iterate over all tasks and check if
   // the assumption is correct. If READER or GLOBAL DS is required for at least one subtask, then
   // corresponding DS should be used for all sub-tasks.
   ocs::DataStore::Id type = ocs::DataStore::LISTENER;
   for (auto *task : packet->tasks) {
      u_long32 operation = task->command;
      u_long32 target = task->target;

      if (operation == ocs::gdi::Command::SGE_GDI_PERMCHECK) {
         // GDI permission requests to check client user and host permissions can be processed with Listener DS
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::SGE_GDI_TRIGGER && (target == ocs::gdi::Target::TargetValue::SGE_MASTER_EVENT || target == ocs::gdi::Target::TargetValue::SGE_SC_LIST || target == ocs::gdi::Target::TargetValue::SGE_EV_LIST || target == ocs::gdi::Target::SGE_DUMMY_LIST)) {
         // Also following requests can be processed with Listener DS:
         //    - shutdown request of qmaster (SGE_MASTER_EVENT)
         //    - trigger scheduling (SGE_SC_LIST)
         //    - termination of event client (SGE_EV_LIST)
         //    - start stop of thread (SGE_DUMMY_LIST)
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::SGE_GDI_GET && (target == ocs::gdi::Target::SGE_EV_LIST || target == ocs::gdi::Target::SGE_DUMMY_LIST)) {
         // show event client list (SGE_EV_LIST); data comes from event master therefor Listener DS possible
         // show thread list (SGE_DUMMY_LIST); data comes from thread main therefor Listener DS possible
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::SGE_GDI_GET) {
         bool is_qconf = (strcmp(packet->commproc, prognames[QCONF]) == 0);
         const lList *master_manager_list = *ocs::DataStore::get_master_list(SGE_TYPE_MANAGER);
         bool is_manager = manop_is_manager(packet, master_manager_list);

         if (is_qconf && is_manager) {
            // get requests from qconf triggered by managers (e.g. GET request for qconf -mq) require GLOBAL DS to avoid outdated data
            type = get_most_restrictive_datastore(type, ocs::DataStore::GLOBAL);
         } else {
            // other GET requests can be processed with READER DS
            type = get_most_restrictive_datastore(type, ocs::DataStore::READER);
         }
      } else {
         // not handled so far -> use GLOBAL DS
         type = get_most_restrictive_datastore(type, ocs::DataStore::GLOBAL);
      }

      // no need to continue. it cannot get worse than requiring the GLOBAL DS
      if (type == ocs::DataStore::GLOBAL) {
         DRETURN(type);
      }
   }

   DRETURN(type);
}

/**
 * @brief Unpack a GDI request, check the sender and queue it for execution
 *
 * The request is answered right away with an error, and never executed, when
 * the sender cannot be verified (sge_security_verify_user(), CS-3128), a
 * request limit is exceeded or the sender lacks the permission.
 *
 * @param aMsg the message received from the communication library
 * @param monitor for monitoring qmaster threads
 */
static void
do_gdi_packet(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // unpack the incoming request
   sge_pack_buffer *pb_in = &(aMsg->buf);
   ocs::gdi::Packet *packet = new ocs::gdi::Packet();

   sge_strlcpy(packet->host, aMsg->snd_host, sizeof(packet->host));
   sge_strlcpy(packet->ip, aMsg->snd_ip, sizeof(packet->ip));
   sge_strlcpy(packet->commproc, aMsg->snd_name, sizeof(packet->commproc));
   packet->commproc_id = aMsg->snd_id;
   packet->response_id = aMsg->request_mid;
   packet->is_intern_request = false;
   packet->request_type = PACKET_GDI_REQUEST;

   bool local_ret = packet->unpack(nullptr, pb_in);
   if (!local_ret) {
      delete packet;
      packet = nullptr;
   }

   // check GDI version
   if (local_ret) {
      local_ret = ocs::Version::do_versions_match(&packet->tasks[0]->answer_list, packet->version, packet->host, packet->commproc, packet->commproc_id);
   }

   // in case of Munge authentication: re-resolve and check user and groups
   if (local_ret && ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      local_ret = ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(pb_in, false, true, true);
   }

   // CS-3710: reject a request that carries the qmaster's own sender identity. sge_qmaster never
   // sends GDI requests to itself over the wire (internal requests do not take this path), so such a
   // credential is the qmaster's own answer/event credential, replayed by a client attempting to
   // act as the admin user. The sender identity is signed by Munge and cannot be forged.
   if (local_ret && ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (ocs::gdi::ClientServerBase::auth_info_sender_is(pb_in, component_get_component_name(),
                                                          component_get_qualified_hostname())) {
         CRITICAL(MSG_QMASTER_REFLECTEDCREDENTIAL_SS, aMsg->snd_host, aMsg->snd_name);
         answer_list_add_sprintf(&(packet->tasks[0]->answer_list), STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR,
                                 MSG_QMASTER_REFLECTEDCREDENTIAL_SS, aMsg->snd_host, aMsg->snd_name);
         local_ret = false;
      }
   }

   // check auth_info (user/group)
   if (local_ret) {
      // copy the identity from the packbuffer, the supplementary groups move to the packet
      packet->take_auth_info(pb_in);

      packet->gdi_session = ocs::SessionManager::get_session_id(packet->user);
   }

   // check CSP mode if enabled
   if (local_ret) {
      if (!sge_security_verify_user(packet->host, packet->commproc, packet->commproc_id, packet->user)) {
         CRITICAL(MSG_SEC_CRED_SSSI, packet->user, packet->host, packet->commproc, (int) packet->commproc_id);
         answer_list_add(&(packet->tasks[0]->answer_list), SGE_EVENT, STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR);
         local_ret = false;   // CS-3128: a refused sender must not have its request executed
      }
   }

   // CS-3125: the condition and the selection of every task must fit the object type of its target; a packet
   // with one malformed task is refused as a whole
   if (local_ret) {
      for (const auto *task : packet->tasks) {
         if (!ocs_request_selection_is_well_typed(task)) {
            WARNING(MSG_QMASTER_REQUESTSELECTION_SSSS, packet->user, packet->host,
                    ocs::gdi::Command::toString(task->command).c_str(),
                    ocs::gdi::Target::targetToString(task->target).c_str());
            answer_list_add(&(packet->tasks[0]->answer_list), SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
            local_ret = false;
            break;
         }
      }
   }

#if defined(WITH_EXTENSIONS)
   // handle GDI request limits but only if request is not triggered by a manager
   if (local_ret) {
      // CS-2633: the manager list and the lists will_exceed_limit() reads live in
      // the listener data store, whose elements the mirror thread removes and frees
      // while merging events. One read lock around the whole block: one acquisition
      // of the FIFO lock, and both decisions are taken against the same snapshot.
      //
      // The lock has to be taken BEFORE the master list pointer is fetched, not
      // merely before it is used - the pointer itself is read out of the store.
      //
      // parse_from_config() runs inside it although it does not touch the data
      // store. What it costs while the lock is held is one LOCK_MASTER_CONF read
      // plus a strdup (mconf_get_gdi_request_limits()), and a re-parse of the
      // limit string only when the configuration actually changed.
      // The order LISTENER -> MASTER_CONF is safe: LOCK_LISTENER is acquired in
      // this file alone, so no configuration path can ever take the two the other
      // way round.
      SGE_LOCK(LOCK_LISTENER, LOCK_READ);
      const lList *master_manager_list = *ocs::DataStore::get_master_list(SGE_TYPE_MANAGER);
      if (!manop_is_manager(packet, master_manager_list)) {
         ocs::RequestLimits& limits_instance = ocs::RequestLimits::get_instance();
         limits_instance.parse_from_config(&packet->tasks[0]->answer_list);

         for (auto *task : packet->tasks) {
            if (limits_instance.will_exceed_limit(packet, task, &packet->tasks[0]->answer_list)) {
               // answer was written by will_exceed_limit()
               local_ret = false;

               // we can stop here. one gdi task is enough to exceed the limit to reject a multi request.
               break;
            }
         }
      }
      SGE_UNLOCK(LOCK_LISTENER, LOCK_READ);
   }
#endif

   // handle request specific requirements already here so that we save time potentially in the worker
   //    - manager/operator permissions
   //    - admin/submit/exec host
   if (local_ret) {
      // CS-2633: the checks resolve the manager and operator lists and the admin
      // and submit host lists in the listener data store, whose elements the mirror
      // thread frees on every merge. This is the permission path, so an unguarded
      // read here does not only risk a crash, it risks an authorisation decision
      // taken on freed memory.
      //
      // Taken once around the whole loop rather than per task: one acquisition of
      // the FIFO lock instead of one per task, and every task of a packet then
      // decides against the same snapshot.
      //
      // It has to be taken HERE and not inside sge_c_gdi_check_execution_permission():
      // that function's helpers are also reached from sge_c_gdi_get_in_listener(),
      // which already runs under this lock further below. LOCK_LISTENER is a FIFO
      // lock (sge_lock_fifo.cc) where a reader queues as soon as a writer waits, so
      // taking it recursively deadlocks against the mirror thread.
      SGE_LOCK(LOCK_LISTENER, LOCK_READ);
      for (auto *task : packet->tasks) {
         local_ret = sge_c_gdi_check_execution_permission(packet, task);
         if (!local_ret) {
            break;
         }
      }
      SGE_UNLOCK(LOCK_LISTENER, LOCK_READ);
   }

   // handle errors that might have happened above and then exit
   if (!local_ret) {
      if (packet != nullptr) {
         init_packbuffer(&packet->pb, 0);

         lList *tmp_answer_list = nullptr;
         packet->pack_header(&tmp_answer_list, &packet->pb);

         for (size_t i = 0; i < packet->tasks.size(); ++i) {
            bool has_next = (i < packet->tasks.size() - 1);
            ocs::gdi::Task *task = packet->tasks[i];

            // data might still be that what client sent initially. no need to re-transfer that
            lFreeList(&task->data_list);

            // for all tasks we pack the answer of the first task which contains general errors
            // like version mismatch, auth_info or security issues.
            packet->pack_task(task, &packet->tasks[0]->answer_list, &packet->pb, has_next);
         }
         ocs::gdi::ClientServerBase::sge_gdi_send_any_request(0, nullptr, packet->host, packet->commproc, packet->commproc_id,
                                                          &packet->pb, ocs::gdi::ClientServerBase::TAG_GDI_REQUEST, packet->response_id, nullptr);
         clear_packbuffer(&packet->pb);
         delete packet;
      }

      DRETURN_VOID;
   }

   // execute request based on the preferred data store type
   // but do this only is secondary DS are not disabled
   //
   // CS-2633: get_gdi_executor_ds() fetches the manager list and asks
   // manop_is_manager(), so this routing decision reads the listener data store
   // just like the permission checks above and needs the same guard. Released
   // again immediately: the LISTENER branch below takes it for the execution
   // itself, and the READER/GLOBAL branches must not hold it while they hand the
   // packet to a queue.
   SGE_LOCK(LOCK_LISTENER, LOCK_READ);
   ocs::DataStore::Id ds_type = get_gdi_executor_ds(packet);
   SGE_UNLOCK(LOCK_LISTENER, LOCK_READ);
   bool ds_enabled = !mconf_get_disable_secondary_ds();
   if (ds_enabled && ds_type == ocs::DataStore::LISTENER) {
      // prepare packbuffer for the clients answer
      init_packbuffer(&(packet->pb), 0);

      lList *tmp_answer_list = nullptr;
      packet->pack_header(&tmp_answer_list, &packet->pb);

      // handle the requests
      SGE_LOCK(LOCK_LISTENER, LOCK_READ);
      for (size_t i = 0; i < packet->tasks.size(); ++i) {
         bool has_next = (i < packet->tasks.size() - 1);
         ocs::gdi::Task *task = packet->tasks[i];
         sge_c_gdi_process_in_listener(packet, task, &(task->answer_list), monitor, has_next);
      }
      SGE_UNLOCK(LOCK_LISTENER, LOCK_READ);

      // send the response
      MONITOR_MESSAGES_OUT(monitor);
      ocs::gdi::ClientServerBase::sge_gdi_send_any_request(0, nullptr, packet->host, packet->commproc, packet->commproc_id,
                                                       &(packet->pb), ocs::gdi::ClientServerBase::TAG_GDI_REQUEST, packet->response_id, nullptr);
      clear_packbuffer(&(packet->pb));
      delete packet;
   } else if (ds_enabled && ds_type == ocs::DataStore::READER) {

      // Default is the global request queue unless readers are enabled
      sge_tq_queue_t *queue = GlobalRequestQueue;
      if (!mconf_get_disable_secondary_ds_reader()) {
         u_long64 session_id = ocs::SessionManager::get_session_id(packet->user);

         // Reader DS is enabled so as default we will use the ReaderRequestQueue unless the auto sessions are enabled
         queue = ReaderRequestQueue;
         if (!mconf_get_disable_automatic_session()) {

            // Sessions are enabled so we have to check if the session is up-to-date
            if (!ocs::SessionManager::is_uptodate(session_id)) {
               queue = ReaderWaitingRequestQueue;
            }
         }
      }

      // Store the decision about the DS also in the packet
      packet->ds_type = ds_type;
      sge_tq_store_notify(queue, SGE_TQ_GDI_PACKET, packet);
      packet = nullptr; // packet is now owned by the queue
   } else {
      DTRACE;
      // add to the worker request queue
      packet->ds_type = ds_type;
      sge_tq_store_notify(GlobalRequestQueue, SGE_TQ_GDI_PACKET, packet);
      packet = nullptr; // packet is now owned by the queue
   }

   DRETURN_VOID;
}

/****** sge_qmaster_process_message/do_report_request() ************************
*  NAME
*     do_report_request() -- Process execd load report
*
*  SYNOPSIS
*     static void do_report_request(struct_msg_t *aMsg)
*
*  FUNCTION
*     Process execd load reports (TAG_REPORT_REQUEST). Unpack a CULL list with
*     the load report from the pack buffer, which is part of 'aMsg'. Process
*     execd load report.
*
*  INPUTS
*     struct_msg_t *aMsg - execd load report message
*
*  RESULT
*     void - none
*
*******************************************************************************/
static void
do_report_request(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // in case of Munge authentication: we only accept reports from the admin user (the same user we are running under)
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&aMsg->buf, true, false, false)) {
         DRETURN_VOID;
      }
   }

#if defined(SECURE)
   /* Load reports are only accepted from admin/root user */
   const char *admin_user = bootstrap_get_admin_user();
   const char *myprogname = component_get_component_name();
   if (!sge_security_verify_unique_identifier(true, admin_user, myprogname, 0,
                                              aMsg->snd_host, aMsg->snd_name, aMsg->snd_id)) {
      DRETURN_VOID;
   }
#endif

   lList *rep = nullptr;
   if (cull_unpack_list(&(aMsg->buf), &rep)) {
      ERROR(SFNMAX, MSG_CULL_FAILEDINCULLUNPACKLISTREPORT);
      DRETURN_VOID;
   }

   // store the request for a handling thread
   ocs_store_packet(aMsg, rep, PACKET_REPORT_REQUEST);

   DRETURN_VOID;
} /* do_report_request */

/**
 * @brief Handle the exit message of an event client
 *
 * Extracts the event client id from the message and removes the event client, if it was
 * registered by the sender of the message.
 *
 * MT-NOTE: do_event_client_exit() is NOT MT safe.
 *
 * @param aMsg the message, its pack buffer holds the event client id
 * @param monitor the monitoring object
 */
static void
do_event_client_exit(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   u_long32 client_id = 0;

   // in case of Munge authentication: re-resolve and check user and groups
   // @todo we do not really use the re-resolved information yet, still would drop messages with fake content
   //       but we should verify the user information below, better, create an event master request instead of
   //       accessing event client data here in listener thread
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&aMsg->buf, false, true, false)) {
         DRETURN_VOID;
      }
   }

   if (unpackint(&(aMsg->buf), &client_id) != PACK_SUCCESS) {
      ERROR(MSG_COM_UNPACKINT_I, 1);
      DPRINTF("%s: client id unpack failed - host %s - sender %s\n", __func__, aMsg->snd_host, aMsg->snd_name);
      DRETURN_VOID;
   }

   DPRINTF("%s: remove client " sge_u32 " - host %s - sender %s\n", __func__, client_id, aMsg->snd_host, aMsg->snd_name);

   // only the user who registered the event client may remove it (CS-3135)
   sge_remove_event_client_of_user(client_id, aMsg->buf.uid);

   DRETURN_VOID;
} /* do_event_client_exit() */

/**
 * @brief handles an ACK request.
 *
 * Requires the global lock to get access to the main data store.
 *
 * Handles:
 *    - an execd sends an ack for a received job
 *    - an execd sends an ack for a signal delivery
 *    - an external event client sends an ack for received events
 *
 * @param packet
 * @param task
 * @param monitor *
 * @param packet Pseudo GDI packet that contains an ACK request
 * @param task Pseudo GDI task containing the ACK list with one ACK element
 * @param monitor Monitoring object
 */
void
sge_c_ack(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // extract information from the task about the ACK
   lList *ack_list = task->data_list;
   const lListElem *ack = lFirst(ack_list);
   u_long32 ack_tag = lGetUlong(ack, ACK_type);
   u_long32 ack_ulong = lGetUlong(ack, ACK_id);
   u_long32 ack_ulong2 = lGetUlong(ack, ACK_id2);
   const char *ack_str = lGetString(ack, ACK_str);
   DPRINTF("ack_ulong=%ld, ack_ulong2=%ld, ack_str=%s\n", ack_ulong, ack_ulong2, ack_str);

   switch (ack_tag) {
   case ACK_SIGJOB:
   case ACK_SIGQUEUE:
      sge_c_job_ack(packet->host, packet->commproc, ack_tag, ack_ulong, ack_ulong2, ack_str, monitor);
      break;

   case ACK_EVENT_DELIVERY:
      // @TODO: is the global lock also here required?
      sge_handle_event_ack_of_user(ack_ulong2, (ev_event) ack_ulong, packet->uid);
      break;
   default:
      // not possible. has been filtered by listener thread already
      ;
   }
   DRETURN_VOID;
}

/***************************************************************/
static void
sge_c_job_ack(const char *host, const char *commproc, u_long32 ack_tag,
              u_long32 ack_ulong, u_long32 ack_ulong2, const char *ack_str, monitoring_t *monitor) {
   lList *answer_list = nullptr;

   DENTER(TOP_LAYER);

   if (strcmp(prognames[EXECD], commproc)) {
      ERROR(MSG_COM_ACK_S, commproc);
      DRETURN_VOID;
   }

   switch (ack_tag) {
      case ACK_SIGJOB: {
         lListElem *jep = nullptr;
         lListElem *jatep = nullptr;
         const lList *master_job_list = *ocs::DataStore::get_master_list(SGE_TYPE_JOB);

         DPRINTF("TAG_SIGJOB\n");
         /* ack_ulong is the jobid */
         if (!(jep = lGetElemUlongRW(master_job_list, JB_job_number, ack_ulong))) {
            ERROR(MSG_COM_ACKEVENTFORUNKNOWNJOB_SU, host, ack_ulong);
            DRETURN_VOID;
         }
         jatep = job_search_task(jep, nullptr, ack_ulong2);
         if (jatep == nullptr) {
            ERROR(MSG_COM_ACKEVENTFORUNKNOWNTASKOFJOB_SUU, host, ack_ulong2, ack_ulong);
            DRETURN_VOID;
         }

         DPRINTF("JOB " sge_u32 ": SIGNAL ACK\n", lGetUlong(jep, JB_job_number));
         lSetUlong(jatep, JAT_pending_signal, 0);
         te_delete_one_time_event(TYPE_SIGNAL_RESEND_EVENT, ack_ulong, ack_ulong2, nullptr);
         {
            dstring buffer = DSTRING_INIT;
            spool_write_object(&answer_list, spool_get_default_context(), jep,
                               job_get_key(lGetUlong(jep, JB_job_number), ack_ulong2, nullptr, &buffer),
                               SGE_TYPE_JOB, true);
            sge_dstring_free(&buffer);
         }
         answer_list_output(&answer_list);

         break;
      }

      case ACK_SIGQUEUE: {
         lListElem *qinstance = nullptr;
         const lListElem *cqueue = nullptr;
         dstring cqueue_name = DSTRING_INIT;
         dstring host_domain = DSTRING_INIT;
         const lList *master_cqueue_list = *ocs::DataStore::get_master_list(SGE_TYPE_CQUEUE);

         cqueue_name_split(ack_str, &cqueue_name, &host_domain, nullptr, nullptr);

         cqueue = lGetElemStr(master_cqueue_list, CQ_name, sge_dstring_get_string(&cqueue_name));

         sge_dstring_free(&cqueue_name);

         if (cqueue != nullptr) {
            const lList *qinstance_list = lGetList(cqueue, CQ_qinstances);

            qinstance = lGetElemHostRW(qinstance_list, QU_qhostname, sge_dstring_get_string(&host_domain));
         }
         sge_dstring_free(&host_domain);

         if (qinstance == nullptr) {
            ERROR(MSG_COM_ACK_QUEUE_SS, host, ack_str);
            DRETURN_VOID;
         }

         DPRINTF("QUEUE %s: SIGNAL ACK\n", lGetString(qinstance, QU_full_name));

         lSetUlong(qinstance, QU_pending_signal, 0);
         te_delete_one_time_event(TYPE_SIGNAL_RESEND_EVENT, 0, 0, lGetString(qinstance, QU_full_name));
         DSTRING_STATIC(dstr, MAX_STRING_SIZE);
         const char *key = sge_dstring_sprintf(&dstr, "%s/%s", lGetString(qinstance, QU_qname),
                                               lGetHost(qinstance, QU_qhostname));
         spool_write_object(&answer_list, spool_get_default_context(), qinstance,
                            key, SGE_TYPE_QINSTANCE, true);
         answer_list_output(&answer_list);
         break;
      }

      default:
         ERROR(MSG_COM_ACK_UNKNOWN_S, host);
   }
   DRETURN_VOID;
}
