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

/** @file
 * @brief Receiving a message and routing it to the thread that answers it
 */

#include "sge_qmaster_process_message.h"

#include <cstring>
#include <string>
#include <utility>
#include <unistd.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_security.h"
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
#include "sgeobj/tom/ocs_tom_all.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_ACK.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_REP.h"

#include "gdi/ocs_gdi_ClientServerBase.h"

#include "comm/cl_commlib.h"

#include "spool/sge_spooling.h"

#include "evm/sge_event_master.h"

#include "sge_c_gdi.h"
#include "msg_qmaster.h"
#include "msg_common.h"
#include "msg_daemons_common.h"
#include "ocs_Bootstrap.h"
#include "tom/ocs_PackCore.h"


static void
do_gdi_packet(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor);

static void
do_report_request(ocs::gdi::ClientServerBase::struct_msg_t *, monitoring_t *monitor);

static void
do_event_client_exit(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor);

static void
sge_c_job_ack(const char *host, const char *commproc, uint32_t ack_tag, uint32_t ack_ulong,
              uint32_t ack_ulong2, const char *ack_str, monitoring_t *monitor);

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
 * @param data_list The list containing the request data (GDI objects/Report or ACK data); the task takes it over
 * @param type The type of the packet
 * @return nothing
 */
static void
ocs_store_packet(const ocs::gdi::ClientServerBase::struct_msg_t *message, ocs::tom::RawListPtr data_list,
                 const gdi_packet_request_type_t type) {
   // create a GDI packet to transport the list to a thread that is able to handle it
   auto *packet = new ocs::gdi::Packet();
   sge_strlcpy(packet->host, message->snd_host, sizeof(packet->host));
   sge_strlcpy(packet->ip, message->snd_ip, sizeof(packet->ip));
   sge_strlcpy(packet->commproc, message->snd_name, sizeof(packet->commproc));
   packet->commproc_id = message->snd_id;
   packet->response_id = message->request_mid;
   packet->is_intern_request = false;
   packet->request_type = type;
   packet->gdi_session = ocs::SessionManager::GDI_SESSION_NONE;

   // Append a pseudo GDI task
   const auto task = new ocs::gdi::Task(ocs::gdi::Target::NO_TARGET, ocs::gdi::Command::NONE,
                                        ocs::gdi::SubCommand::NONE, std::move(data_list), {}, {}, {});
   packet->append_task(task);

   // Put the packet into the task queue so that workers can handle it
   GlobalRequestQueue.store_notify(ocs::uti::TaskType::GDI_PACKET, packet);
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

   while (ocs::tom::buffer_has_unread(&(message->buf))) {
      ocs::tom::ElementPtr<ocs::tom::ACK> ack;

      // get the ACK element; bytes that cannot be unpacked end the request, as tom_unpack_elem() failing did.
      // The element type comes from the wire: an element of another type throws here, as the checked handle on
      // the unpacked element threw before.
      try {
         ack = ocs::tom::ElementPtr<ocs::tom::ACK>::unpack(message->buf);
      } catch (const ocs::tom::PackException &) {
         ERROR("failed unpacking ACK");
         DRETURN_VOID;
      }

      // check the tag and the sender
      uint32_t ack_tag = ack->get<ACK_type>();
      if (ack_tag == ACK_SIGJOB || ack_tag == ACK_SIGQUEUE) {
         if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
            // messages needs to come from execd running as same admin user or root
            if (message->buf.uid != component_get_uid() && message->buf.uid != 0) {
               ERROR(MSG_MESSAGE_FROM_DAEMON_WRONG_UID_SSUU, message->snd_host, message->snd_name, message->buf.uid, component_get_uid());
               DRETURN_VOID;
            }
         }
      } else if (ack_tag == ACK_EVENT_DELIVERY) {
         // the event master thread checks that the event client belongs to the sender,
         // see sge_handle_event_ack_of_user()
         ;
      } else {
         // unknown tag
         ERROR(MSG_COM_UNKNOWN_TAG, ack_tag);
         DRETURN_VOID;
      }

      // store the request for a handling thread
      if (ack_tag == ACK_EVENT_DELIVERY) {
         // event ACKs are handled in the event master thread
         // sge_handle_event_ack stores them into the event master message queue
         uint32_t ack_ulong = ack->get<ACK_id>();
         const uint32_t ack_ulong2 = ack->get<ACK_id2>();
         sge_handle_event_ack_of_user(ack_ulong2, (ev_event) ack_ulong, message->buf.uid);
      } else {
         // sge_c_ack() will be called by the worker thread to execute the ACK request stored here
         auto ack_list = ocs::tom::ListPtr<ocs::tom::ACK>::create_like("ACK list", ack.get());
         ack_list->push_back(std::move(ack));
         ocs_store_packet(message, ocs::tom::RawListPtr(std::move(ack_list)), PACKET_ACK_REQUEST);
      }
   }
}


/**
 * @brief Entry point for qmaster message handling
 *
 * Get a pending message. Handle message based on message tag.
 *
 * @param monitor for monitoring qmaster threads
 *
 * @note MT-NOTE: thread safety needs to be verified!
 *       MT-NOTE:
 *       MT-NOTE: This function should only be used as a 'thread function'
 */
void
sge_qmaster_process_message(monitoring_t *monitor) {
   DENTER(TOP_LAYER);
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

   int res;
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
      ocs::tom::clear_buffer(&(msg.buf));
   }

   DRETURN_VOID;
} /* sge_qmaster_process_message */

/**
 * @brief The object type of the target of a request task (CS-3125)
 *
 * The type of the table entry of the target, or for the targets without
 * generic handling the one type their objects have.
 *
 * @param task the request task
 * @return the full descriptor of the type, or nullptr when the target has no fixed object type
 */
static const ocs::tom::FieldDescr *
ocs_request_object_type(const ocs::gdi::Task *task) {
   const gdi_object_t *object = get_gdi_object(task->target);
   if (object != nullptr && object->type != nullptr) {
      return object->type;
   }
   // targets without generic handling, whose request data still has one type
   switch (task->target) {
      case ocs::gdi::Target::JB_LIST:    return ocs::tom::JB::descriptor.e;
      case ocs::gdi::Target::EV_LIST:    return ocs::tom::EV::descriptor.e;
      case ocs::gdi::Target::CONF_LIST:  return ocs::tom::CONF::descriptor.e;
      case ocs::gdi::Target::SC_LIST:    return ocs::tom::SC::descriptor.e;
      case ocs::gdi::Target::STN_LIST:   return ocs::tom::STN::descriptor.e;
      case ocs::gdi::Target::ORDER_LIST: return ocs::tom::OR::descriptor.e;
      default:                           return nullptr;
   }
}

/**
 * @brief The descriptor of the objects a client sends for a target and command (CS-3125)
 *
 * Adding, modifying and copying send objects of the target's type; deleting
 * sends ID elements for jobs and advance reservations and objects of the
 * target's type otherwise; triggering sends ID elements for execution hosts,
 * queues and jobs and ID elements or objects of the target's type otherwise;
 * procedures send parameter bundles. For any other command the type of
 * the data is not fixed.
 *
 * @param task the request task
 * @param data_descr the descriptor of the data the client sent
 * @return the descriptor the data has to match, possibly reduced, or nullptr when its type is not fixed
 */
static const ocs::tom::FieldDescr *
ocs_request_data_type(const ocs::gdi::Task *task, const ocs::tom::FieldDescr *data_descr) {
   const ocs::tom::FieldDescr *object_type = ocs_request_object_type(task);

   switch (task->command) {
      case ocs::gdi::Command::ADD:
      case ocs::gdi::Command::MOD:
      case ocs::gdi::Command::COPY:
         return object_type;
      case ocs::gdi::Command::DEL:
         // jobs and advance reservations are deleted by ID elements, every other object by an element of
         // its own type; the worker builds checked handles of exactly these types
         return task->target == ocs::gdi::Target::JB_LIST || task->target == ocs::gdi::Target::AR_LIST
                   ? ocs::tom::ID::descriptor.e
                   : object_type;
      case ocs::gdi::Command::TRIGGER:
         // the worker triggers (execd shutdown, queue and job state changes) read ID elements only
         if (task->target == ocs::gdi::Target::EH_LIST || task->target == ocs::gdi::Target::CQ_LIST ||
             task->target == ocs::gdi::Target::JB_LIST) {
            return ocs::tom::ID::descriptor.e;
         }
         return ocs::tom::same_type(data_descr, ocs::tom::ID::descriptor.e) ? ocs::tom::ID::descriptor.e : object_type;
      case ocs::gdi::Command::GET_PROCEDURE:
      case ocs::gdi::Command::MOD_PROCEDURE:
         return ocs::tom::SPP::descriptor.e;
      default:
         return nullptr;
   }
}

/**
 * @brief Whether the data of a request task has the structure its target and command expect (CS-3125)
 *
 * The data list and everything below it must be of the expected types, a
 * reduced descriptor of a type is accepted. Checked in the listener thread,
 * before a worker takes the request: it reads static information only and
 * needs no lock. Without the check a sublist of another type reached the
 * object functions - with elements qmaster aborted at the first field
 * access, an empty one was stored in the master object.
 *
 * @param task the request task
 * @return true if the data is well typed or there is none
 */
static bool
ocs_request_data_is_well_typed(const ocs::gdi::Task *task) {
   const ocs::tom::ConstRawList data(task->data_list);
   if (!data) {
      return true;
   }
   return ocs_object_list_verify_type(data, ocs_request_data_type(task, data.descr()));
}

/**
 * @brief Whether the condition and the selection of fields of a request task fit the object type of its target,
 *        or are absent (CS-3125)
 *
 * qmaster selects with them from the master list of the target, in the
 * listener, worker or reader thread or straight into the answer when it packs
 * it. The evaluation of a condition whose field has another type at the
 * position the condition names aborts qmaster, and the position itself is not
 * checked against the type; both come from the client. The type is that of
 * ocs_request_object_type(), else the type of the master list of the target
 * (job scheduling info, categories). A target without either does not select
 * with them, and procedures carry their parameters in the data; they are not
 * checked then.
 *
 * @param task the request task
 * @return true if both fit the object type of the target, are absent, or the target has no fixed object type
 */
static bool
ocs_request_selection_is_well_typed(const ocs::gdi::Task *task) {
   if (task->condition == nullptr && task->enumeration == nullptr) {
      return true;
   }
   const ocs::tom::FieldDescr *object_type = ocs_request_object_type(task);
   if (object_type == nullptr && task->target != ocs::gdi::Target::PROCEDURE) {
      const gdi_object_t *object = get_gdi_object(task->target);
      if (object != nullptr && object->list_type != SGE_TYPE_NONE) {
         object_type = object_type_get_descr(object->list_type);
      }
   }
   if (object_type == nullptr) {
      return true;
   }
   return ocs::tom::where_fits(task->condition.get(), object_type) &&
          ocs::tom::what_fits_deep(task->enumeration.get(), object_type);
}

/** @brief The data store that satisfies both of two requirements
 *
 * A request that touches several object types has to be answered from one
 * store, and that store must be at least as current as the strictest of them
 * demands - otherwise part of the answer would come from a stale mirror.
 *
 * @param type1 one requirement
 * @param type2 the other
 * @return the more restrictive of the two
 */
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
   } else if (strcmp(packet->commproc, to_cstr(DRMAA)) == 0) {
      // DRMAA-requests will only be handled by reader if automatic sessions are enabled
      if (mconf_get_disable_automatic_session()) {
         DRETURN(ocs::DataStore::GLOBAL);
      }
   } else if (strcmp(packet->commproc, to_cstr(EXECD)) == 0 && mconf_get_disable_secondary_ds_execd()) {
      // request coming from execd should be handled with global DS if secondary DS are disabled for execd
      DRETURN(ocs::DataStore::GLOBAL);
   }

   // check the tasks
   //
   // Assume that the Listener DS is sufficient for the request. Iterate over all tasks and check if
   // the assumption is correct. If READER or GLOBAL DS is required for at least one subtask, then
   // corresponding DS should be used for all sub-tasks.
   ocs::DataStore::Id type = ocs::DataStore::LISTENER;
   for (const auto *task : packet->tasks) {
      const auto operation = task->command;
      const auto target = task->target;

      if (operation == ocs::gdi::Command::PERMCHECK) {
         // GDI permission requests to check client user and host permissions can be processed with Listener DS
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::TRIGGER && (target == ocs::gdi::Target::MASTER_EVENT || target == ocs::gdi::Target::SC_LIST || target == ocs::gdi::Target::EV_LIST || target == ocs::gdi::Target::DUMMY_LIST)) {
         // Also following requests can be processed with Listener DS:
         //    - shutdown request of qmaster (SGE_MASTER_EVENT)
         //    - trigger scheduling (SGE_SC_LIST)
         //    - termination of event client (SGE_EV_LIST)
         //    - start stop of thread (SGE_DUMMY_LIST)
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::GET && (target == ocs::gdi::Target::EV_LIST || target == ocs::gdi::Target::DUMMY_LIST)) {
         // show event client list (SGE_EV_LIST); data comes from event master therefor Listener DS possible
         // show thread list (SGE_DUMMY_LIST); data comes from thread main therefor Listener DS possible
         type = get_most_restrictive_datastore(type, ocs::DataStore::LISTENER);
      } else if (operation == ocs::gdi::Command::GET_PROCEDURE) {
         // Procedures are read only and can get processed by reader threads in
         // parallel - with the same exception the plain GET below makes: a
         // manager running qconf is served from the GLOBAL DS, so that a read
         // issued right after a write, or right after a qmaster restart, cannot
         // see a mirror that has not caught up yet. Moving the qconf read path
         // into a procedure (CS-2799) must not drop that guarantee.
         if (strcmp(packet->commproc, to_cstr(QCONF)) == 0 && manop_is_manager(packet)) {
            type = get_most_restrictive_datastore(type, ocs::DataStore::GLOBAL);
         } else {
            type = get_most_restrictive_datastore(type, ocs::DataStore::READER);
         }
      } else if (operation == ocs::gdi::Command::MOD_PROCEDURE) {
         // A procedure that may change state always needs the GLOBAL DS. Unlike
         // GET_PROCEDURE above there is no reader option to weigh: the reader
         // threads must never see it, and the global queue is what puts it on a
         // worker, where it takes the write lock because it is deliberately
         // absent from the read exemption in sge_thread_worker.cc. The final
         // else below would reach the same answer; it is spelled out so that
         // the routing of a write does not rest on a fallthrough.
         type = get_most_restrictive_datastore(type, ocs::DataStore::GLOBAL);
      } else if (operation == ocs::gdi::Command::GET) {
         bool is_qconf = (strcmp(packet->commproc, to_cstr(QCONF)) == 0);
         bool is_manager = manop_is_manager(packet);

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
 * @brief Handle a GDI request in the listener: unpack, check and authorise it, then queue it for a worker
 *
 * A request that fails here is answered at once with the answer of its first task; the data the client sent is
 * not sent back.
 *
 * @param aMsg the message holding the packed request
 * @param monitor for monitoring qmaster threads
 * @return nothing
 */
static void
do_gdi_packet(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // unpack the incoming request
   sge_pack_buffer *pb_in = &aMsg->buf;
   auto *packet = new ocs::gdi::Packet();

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
         CRITICAL_ANSWER(&(packet->tasks[0]->answer_list), STATUS_ENOSUCHUSER,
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

   if (local_ret) {
      if (!sge_security_verify_user(packet->host, packet->commproc, packet->commproc_id, packet->user)) {
         CRITICAL_ANSWER(&(packet->tasks[0]->answer_list), STATUS_ENOSUCHUSER, MSG_SEC_CRED_SSSI, packet->user,
                         packet->host, packet->commproc, (int) packet->commproc_id);
         local_ret = false;   // CS-3128: a refused sender must not have its request executed
      }
   }

   // CS-3125: the data, the condition and the selection of every task must have the structure its target and
   // command expect; a packet with one malformed task is refused as a whole, as the request limits below decide
   // the whole packet at once
   if (local_ret) {
      for (const auto *task : packet->tasks) {
         if (!ocs_request_data_is_well_typed(task)) {
            ERROR_ANSWER(&(packet->tasks[0]->answer_list), STATUS_ESYNTAX, MSG_QMASTER_REQUESTSTRUCTURE_SSSS,
                         packet->user, packet->host, ocs::gdi::to_string(task->command).c_str(),
                         ocs::gdi::to_string(task->target).c_str());
            local_ret = false;
            break;
         }
         if (!ocs_request_selection_is_well_typed(task)) {
            ERROR_ANSWER(&(packet->tasks[0]->answer_list), STATUS_ESYNTAX, MSG_QMASTER_REQUESTSELECTION_SSSS,
                         packet->user, packet->host, ocs::gdi::to_string(task->command).c_str(),
                         ocs::gdi::to_string(task->target).c_str());
            local_ret = false;
            break;
         }
      }
   }

#if defined(WITH_EXTENSIONS)
   // handle GDI request limits but only if request is not triggered by a manager
   if (local_ret) {
      // CS-2633: manop_is_manager() reads the reserved manager userset and
      // will_exceed_limit() reads the userset and the host group list, all of them
      // in the listener data store, whose elements the mirror thread removes and
      // frees while merging events. One read lock around the whole block: one
      // acquisition of the FIFO lock instead of two, and both decisions are then
      // taken against the same snapshot.
      //
      // parse_from_config() runs inside it although it does not touch the data
      // store. What it costs while the lock is held is one LOCK_MASTER_CONF read
      // plus a copy (mconf_get_gdi_request_limits()), and a re-parse of the
      // limit string only when the configuration actually changed. Pulling it out
      // would buy a second acquisition of the store lock, or make it run for
      // managers too.
      // The order LISTENER -> MASTER_CONF is safe: LOCK_LISTENER is acquired in
      // this file alone, so no configuration path can ever take the two the other
      // way round.
      ocs::uti::ScopedLock listener_lock(LOCK_LISTENER, LOCK_READ);
      if (!manop_is_manager(packet)) {
         ocs::RequestLimits& limits_instance = ocs::RequestLimits::get_instance();
         limits_instance.parse_from_config(&packet->tasks[0]->answer_list);

         // The whole packet is decided at once: one gdi task over the limit is
         // enough to reject a multi request, and a rejected packet must then not
         // have booked anything either.
         if (limits_instance.will_exceed_limit(packet, &packet->tasks[0]->answer_list)) {
            // answer was written by will_exceed_limit()
            local_ret = false;
         }
      }
      listener_lock.unlock();
   }
#endif

   // handle request specific requirements already here so that we save time potentially in the worker
   //    - manager/operator permissions
   //    - admin/submit/exec host
   if (local_ret) {
      // CS-2633: the checks resolve the reserved manager/operator usersets and the
      // reserved @admin_hosts/@submit_hosts host groups in the listener data store,
      // whose elements the mirror thread frees on every merge. This is the
      // permission path, so an unguarded read here does not only risk a crash, it
      // risks an authorisation decision taken on freed memory.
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
      ocs::uti::ScopedLock listener_lock(LOCK_LISTENER, LOCK_READ);
      for (auto *task : packet->tasks) {
         local_ret = sge_c_gdi_check_execution_permission(packet, task);
         if (!local_ret) {
            break;
         }
      }
      listener_lock.unlock();
   }

   // handle errors that might have happened above and then exit
   if (!local_ret) {
      if (packet != nullptr) {
         ocs::tom::try_init_buffer(&packet->pb, 0);

         ocs::tom::ListPtr<ocs::tom::AN> tmp_answer_list;
         packet->pack_header(&tmp_answer_list, &packet->pb);

         for (size_t i = 0; i < packet->tasks.size(); ++i) {
            bool has_next = (i < packet->tasks.size() - 1);
            ocs::gdi::Task *task = packet->tasks[i];

            // data might still be that what client sent initially. no need to re-transfer that
            task->reset_data_list();

            // for all tasks we pack the answer of the first task which contains general errors
            // like version mismatch, auth_info or security issues.
            packet->pack_task(task, &packet->tasks[0]->answer_list, &packet->pb, has_next);
         }
         ocs::gdi::ClientServerBase::sge_gdi_send_any_request(0, nullptr, packet->host, packet->commproc, packet->commproc_id,
                                                          &packet->pb, ocs::gdi::ClientServerBase::TAG_GDI_REQUEST, packet->response_id, nullptr);
         ocs::tom::clear_buffer(&packet->pb);
         delete packet;
      }

      DRETURN_VOID;
   }

   // execute request based on the preferred data store type
   // but do this only is secondary DS are not disabled
   //
   // CS-2633: get_gdi_executor_ds() asks manop_is_manager(), so this routing
   // decision reads the listener data store just like the permission checks above
   // and needs the same guard. Released again immediately: the LISTENER branch
   // below takes it for the execution itself, and the READER/GLOBAL branches must
   // not hold it while they hand the packet to a queue.
   ocs::uti::ScopedLock listener_lock(LOCK_LISTENER, LOCK_READ);
   const ocs::DataStore::Id ds_type = get_gdi_executor_ds(packet);
   listener_lock.unlock();
   bool ds_enabled = !mconf_get_disable_secondary_ds();
   if (ds_enabled && ds_type == ocs::DataStore::LISTENER) {
      // prepare pack=buffer for the clients answer
      ocs::tom::try_init_buffer(&(packet->pb), 0);

      ocs::tom::ListPtr<ocs::tom::AN> tmp_answer_list;
      packet->pack_header(&tmp_answer_list, &packet->pb);

      // handle the requests
      listener_lock.lock();
      for (size_t i = 0; i < packet->tasks.size(); ++i) {
         bool has_next = (i < packet->tasks.size() - 1);
         ocs::gdi::Task *task = packet->tasks[i];
         sge_c_gdi_process_in_listener(packet, task, &(task->answer_list), monitor, has_next);
      }
      listener_lock.unlock();

      // send the response
      MONITOR_MESSAGES_OUT(monitor);
      ocs::gdi::ClientServerBase::sge_gdi_send_any_request(0, nullptr, packet->host, packet->commproc, packet->commproc_id,
                                                       &(packet->pb), ocs::gdi::ClientServerBase::TAG_GDI_REQUEST, packet->response_id, nullptr);
      ocs::tom::clear_buffer(&(packet->pb));
      delete packet;
   } else if (ds_enabled && ds_type == ocs::DataStore::READER) {

      // Default is the global request queue unless readers are enabled
      ocs::uti::TaskQueue *queue = &GlobalRequestQueue;
      if (!mconf_get_disable_secondary_ds_reader()) {
         const uint64_t session_id = ocs::SessionManager::get_session_id(packet->user);

         // Reader DS is enabled so as default we will use the ReaderRequestQueue unless the auto sessions are enabled
         queue = &ReaderRequestQueue;
         if (!mconf_get_disable_automatic_session()) {

            // Sessions are enabled so we have to check if the session is up-to-date
            if (!ocs::SessionManager::is_uptodate(session_id)) {
               queue = &ReaderWaitingRequestQueue;
            }
         }
      }

      // Store the decision about the DS also in the packet
      packet->ds_type = ds_type;
      queue->store_notify(ocs::uti::TaskType::GDI_PACKET, packet);
   } else {
      DTRACE;
      // add to the worker request queue
      packet->ds_type = ds_type;
      GlobalRequestQueue.store_notify(ocs::uti::TaskType::GDI_PACKET, packet);
   }

   DRETURN_VOID;
}

/**
 * @brief Process execd load report
 *
 * Process execd load reports (TAG_REPORT_REQUEST). Unpack a list with
 * the load report from the pack buffer, which is part of 'aMsg'. Process
 * execd load report.
 *
 * @param aMsg execd load report message
 */
static void
do_report_request(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // in case of Munge authentication: we only accept reports from the admin user (the same user we are running under)
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&aMsg->buf, true, false, false)) {
         DRETURN_VOID;
      }
   }


   ocs::tom::ListPtr<ocs::tom::REP> rep;
   try {
      rep = ocs::tom::ListPtr<ocs::tom::REP>::unpack(aMsg->buf);
   } catch (const ocs::tom::PackException &) {
      // the bytes cut off or no memory, where tom_unpack_list() returned an error
      ERROR(SFNMAX, MSG_QMASTER_UNPACKREPORTFAILED);
      DRETURN_VOID;
   } catch (const ocs::tom::FieldException &) {
      // a list of another type than reports: refused here, so a worker thread never meets it
      ERROR(SFNMAX, MSG_QMASTER_UNPACKREPORTFAILED);
      DRETURN_VOID;
   }

   // store the request for a handling thread; the pseudo GDI task of the packet holds its data raw
   ocs_store_packet(aMsg, ocs::tom::RawListPtr(std::move(rep)), PACKET_REPORT_REQUEST);

   DRETURN_VOID;
} /* do_report_request */

/**
 * @brief Handle the exit message of an event client
 *
 * Extracts the event client id from the message and removes the event client, if it was
 * registered by the user and from the commlib endpoint that sent the message.
 *
 * MT-NOTE: do_event_client_exit() is NOT MT safe.
 *
 * @param aMsg the message, its pack buffer holds the event client id
 * @param monitor the monitoring object
 */
static void
do_event_client_exit(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint32_t client_id = 0;

   // in case of Munge authentication: re-resolve and check user and groups
   // @todo we do not really use the re-resolved information yet, still would drop messages with fake content
   //       but we should verify the user information below, better, create an event master request instead of
   //       accessing event client data here in listener thread
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE)) {
      if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&aMsg->buf, false, true, false)) {
         DRETURN_VOID;
      }
   }

   if (ocs::tom::try_get_uint32(&(aMsg->buf), &client_id) != PACK_SUCCESS) {
      ERROR(MSG_COM_UNPACKINT_I, 1);
      DPRINTF("%s: client id unpack failed - host %s - sender %s\n", __func__, aMsg->snd_host, aMsg->snd_name);
      DRETURN_VOID;
   }

   DPRINTF("%s: remove client " sge_u32 " - host %s - sender %s\n", __func__, client_id, aMsg->snd_host, aMsg->snd_name);

   // only the user who registered the event client may remove it (CS-3135), and only from the endpoint that
   // registered it (CS-3359)
   sge_remove_event_client_of_user(client_id, aMsg->buf.uid, aMsg->snd_host, aMsg->snd_name, aMsg->snd_id);

   DRETURN_VOID;
}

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
 * @param packet Pseudo GDI packet that contains an ACK request
 * @param task Pseudo GDI task containing the ACK list with one ACK element
 * @param monitor Monitoring object
 */
void
sge_c_ack(const ocs::gdi::Packet *packet, const ocs::gdi::Task *task, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   // extract information from the task about the ACK; the listener built the list of ACK itself
   const auto ack = ocs::tom::ConstList<ocs::tom::ACK>::from_typed(task->data_list).front();
   const uint32_t ack_tag = ack.get<ACK_type>();
   uint32_t ack_ulong = ack.get<ACK_id>();
   const uint32_t ack_ulong2 = ack.get<ACK_id2>();
   const char *ack_str = ack.get<ACK_str>();
   DPRINTF("ack_ulong=" sge_u32 ", ack_ulong2=" sge_u32 ", ack_str=%s\n", ack_ulong, ack_ulong2,
           ack_str != nullptr ? ack_str : "(null)");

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

/**
 * @brief Handle an execd's acknowledgement of a job or queue signal
 *
 * @param host the sending host
 * @param commproc the sending component, must be execd
 * @param ack_tag ACK_SIGJOB or ACK_SIGQUEUE
 * @param ack_ulong the job id for a job signal
 * @param ack_ulong2 the task id for a job signal
 * @param ack_str the full queue instance name for a queue signal
 * @param monitor for monitoring qmaster threads
 */
static void
sge_c_job_ack(const char *host, const char *commproc, const uint32_t ack_tag,
              const uint32_t ack_ulong, const uint32_t ack_ulong2, const char *ack_str, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   if (strcmp(to_cstr(EXECD), commproc) != 0) {
      ERROR(MSG_COM_ACK_S, commproc);
      DRETURN_VOID;
   }

   switch (ack_tag) {
      case ACK_SIGJOB: {
         const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();

         DPRINTF("TAG_SIGJOB\n");
         /* ack_ulong is the jobid */
         const ocs::tom::Element<ocs::tom::JB> jep = master_job_list.find_first<JB_job_number>(ack_ulong);
         if (jep == nullptr) {
            ERROR(MSG_COM_ACKEVENTFORUNKNOWNJOB_SU, host, ack_ulong);
            DRETURN_VOID;
         }
         const auto jatep = job_search_task(jep, nullptr, ack_ulong2);
         if (jatep == nullptr) {
            ERROR(MSG_COM_ACKEVENTFORUNKNOWNTASKOFJOB_SUU, host, ack_ulong2, ack_ulong);
            DRETURN_VOID;
         }

         DPRINTF("JOB " sge_u32 ": SIGNAL ACK\n", ack_ulong);
         jatep.set<JAT_pending_signal>(0);
         te_delete_one_time_event(TYPE_SIGNAL_RESEND_EVENT, ack_ulong, ack_ulong2, nullptr);
         spool_write_object(&answer_list, spool_get_default_context(), jep,
                            ocs_job_key(jep.get<JB_job_number>(), ack_ulong2, nullptr).c_str(),
                            SGE_TYPE_JOB);
         answer_list_output(&answer_list);

         break;
      }

      case ACK_SIGQUEUE: {
         const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
         std::string host_domain;
         std::string cqueue_name;
         ocs_cqueue_name_split(ack_str, cqueue_name, host_domain, nullptr, nullptr);

         // a missing part is looked up as nullptr, as the text of the unwritten dstrings was
         const ocs::tom::Element<ocs::tom::CQ> cqueue =
                 master_cqueue_list.find_first<CQ_name>(cqueue_name.empty() ? nullptr : cqueue_name.c_str());

         ocs::tom::Element<ocs::tom::QU> qinstance = nullptr;
         if (cqueue != nullptr) {
            const ocs::tom::List<ocs::tom::QU> qinstance_list = cqueue.get<CQ_qinstances>();

            qinstance = qinstance_list.find_first<QU_qhostname>(
               ocs::tom::Host(host_domain.empty() ? nullptr : host_domain.c_str()));
         }

         if (qinstance == nullptr) {
            ERROR(MSG_COM_ACK_QUEUE_SS, host, ack_str);
            DRETURN_VOID;
         }

         DPRINTF("QUEUE %s: SIGNAL ACK\n", qinstance.get<QU_full_name>());

         qinstance.set<QU_pending_signal>(0);
         te_delete_one_time_event(TYPE_SIGNAL_RESEND_EVENT, 0, 0, qinstance.get<QU_full_name>());
         // the spool key "<cqueue>/<host>"; the former fixed buffer of MAX_STRING_SIZE was no wanted bound
         std::string key;
         ocs::uti::sprintf_append(key, "%s/%s", qinstance.get<QU_qname>(), qinstance.get<QU_qhostname>().c_str());
         spool_write_object(&answer_list, spool_get_default_context(), qinstance,
                            key.c_str(), SGE_TYPE_QINSTANCE);
         answer_list_output(&answer_list);
         break;
      }

      default:
         ERROR(MSG_COM_ACK_UNKNOWN_S, host);
   }
   DRETURN_VOID;
}
