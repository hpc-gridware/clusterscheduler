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
 *  Portions of this software are Copyright (c) 2025-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Message exchange shared by GDI client and server
 */

#include <arpa/inet.h>

#include "uti/ocs_Alloc.h"
#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_profiling.h"
#include "uti/sge_hostname.h"
#include "uti/sge_unistd.h"
#include "uti/sge_component.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"

#include "gdi/msg_gdilib.h"
#include "gdi/sge_gdi_data.h"

#include "sgeobj/sge_answer.h"

#include "ocs_gdi_ClientServerBase.h"
#include "tom/ocs_PackCore.h"

namespace {
   /**
    * @brief Owns a message received from commlib and its sender endpoint until the scope ends
    *
    * Every return path of a receive function frees both, also the early ones on an error (CS-3230).
    * The members are handed to cl_commlib_receive_message() by address; the free functions accept
    * nullptr and set the pointers to nullptr, so a member freed or handed over earlier is skipped.
    */
   struct OcsReceivedMessage {
      cl_com_message_t *message = nullptr;   ///< the received message, nullptr if none
      cl_com_endpoint_t *sender = nullptr;   ///< the sender of the message, nullptr if none

      OcsReceivedMessage() = default;
      OcsReceivedMessage(const OcsReceivedMessage &) = delete;
      OcsReceivedMessage &operator=(const OcsReceivedMessage &) = delete;

      /** @brief Free the message and the sender, whichever is still held */
      ~OcsReceivedMessage() {
         cl_com_free_message(&message);
         cl_com_free_endpoint(&sender);
      }
   };
} // namespace

/**
 * @brief Whether the sender host and component name of a received message fit into the GDI buffers
 *
 * The callers keep both names in buffers of CL_MAXHOSTNAMELEN bytes. Neither name is bounded where it comes
 * from: the component name is chosen by the client in its connect message, the host name is what the
 * resolver returns. A name that does not fit is refused, not cut: a cut name could equal the name of another
 * host or component (CS-3224, cf. CS-3214).
 *
 * @param sender the sender of the message, may be nullptr
 * @return true if both names fit or there is no sender, false (and an error is logged) otherwise
 */
static bool
ocs_gdi_sender_names_fit(const cl_com_endpoint_t *sender) {
   DENTER(GDI_LAYER);
   bool ret = true;
   if (sender != nullptr) {
      const size_t host_len = sender->comp_host.size();
      const size_t name_len = sender->comp_name.size();
      if (host_len >= CL_MAXHOSTNAMELEN || name_len >= CL_MAXHOSTNAMELEN) {
         ERROR(MSG_GDI_SENDERNAMETOOLONG_UUUU, static_cast<uint32_t>(sender->comp_id),
               static_cast<uint32_t>(host_len), static_cast<uint32_t>(name_len),
               static_cast<uint32_t>(CL_MAXHOSTNAMELEN - 1));
         ret = false;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Make the bytes of a pack buffer that is to be sent end where packing ended
 *
 * The bytes in use of a buffer that was written are exactly the packed ones; this only matters for a buffer that
 * was read before, whose bytes reach beyond the read position. Before CS-3262 the send took #sge_pack_buffer
 * bytes_used bytes; it now hands the whole ocs::ByteBuffer over.
 *
 * @param pb the buffer to be sent
 */
static void
ocs_gdi_trim_to_packed(sge_pack_buffer *pb) {
   if (pb->bytes_used < pb->bytes.size()) {
      pb->bytes.resize(pb->bytes_used);   // shrinking keeps the block, it cannot fail
   }
}

/**
 * @brief Send bytes as one message, to qmaster or, through a second handle, to an execd
 *
 * @todo The handle to an execd (for `qrsh -inherit`) should be passed in by the caller instead of being looked up
 *       or created here.
 *
 * @note MT-NOTE: gdi_send_message() is MT safe (assumptions)
 *
 * @param synchron non-zero to wait until the message has been delivered
 * @param tocomproc name of the receiving component, e.g. `execd`
 * @param toid commlib id of the receiver, 0 for any
 * @param tohost host to send to
 * @param tag what the message contains
 * @param payload the bytes; taken over by commlib unless it refuses the arguments, see cl_commlib_send_message()
 * @param[out] mid receives the message id, may be nullptr
 * @return CL_RETVAL_OK on success, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::gdi_send_message(const int synchron, const char *tocomproc, const int toid,
                                             const char *tohost, const int tag, ocs::ByteBuffer &&payload,
                                             uint32_t *mid) {
   DENTER(GDI_LAYER);

   /* CR- TODO: This is for tight integration of qrsh -inherit
    *
    *       All GDI functions normally connect to qmaster, but
    *       qrsh -inhert want's to talk to execd. A second handle
    *       is created. All gdi functions should accept a pointer
    *       to a cl_com_handle_t* handle and use this handle to
    *       send/receive messages to the correct endpoint.
    */
   if (tocomproc[0] == '\0') {
      DEBUG("tocomproc is empty string\n");
   }
   int use_execd_handle = 0;
   switch (component_get_component_id()) {
      case QMASTER:
      case EXECD:
         use_execd_handle = 0;
         break;
      default:
         if (strcmp(tocomproc, to_cstr(QMASTER)) == 0) {
            use_execd_handle = 0;
         } else {
            if (tocomproc != nullptr && tocomproc[0] != '\0') {
               use_execd_handle = 1;
            }
         }
   }

   cl_com_handle_t *handle = nullptr;
   if (use_execd_handle == 0) {
      /* normal gdi send to qmaster */
      DEBUG("standard gdi request to qmaster\n");
      handle = cl_com_get_handle(component_get_component_name(), 0);
   } else {
      int execd_port = sge_get_execd_port();
      /* we have to send a message to another component than qmaster */
      DEBUG("search handle to \"%s\"\n", tocomproc);
      handle = cl_com_get_handle("execd_handle", 0);
      if (handle == nullptr) {
         int commlib_error = CL_RETVAL_OK;
         cl_framework_t communication_framework = CL_CT_TCP;
         DEBUG("creating handle to \"%s\"\n", tocomproc);
         if (Bootstrap::has_security_mode(Bootstrap::BS_SEC_MODE_TLS)) {
#if defined(OCS_WITH_OPENSSL)
            DPRINTF("using communication lib with TLS framework (execd_handle)\n");
            communication_framework = CL_CT_SSL_TLS;
            // the execd names its certificate after its resolved host name, but the caller may
            // have given a short name or an alias, e.g. qrsh -inherit <host> (CS-3288)
            std::string resolved_host;
            commlib_error = cl_com_cached_gethostbyname(tohost, &resolved_host, nullptr, nullptr,
                                                        nullptr);
            if (commlib_error != CL_RETVAL_OK) {
               ERROR(MSG_GDI_CANT_CREATE_HANDLE_TOEXECD_S, tocomproc);
               ERROR(SFNMAX, cl_get_error_text(commlib_error));
               DRETURN(commlib_error);
            }
            ocs::tom::ListPtr<ocs::tom::AN> answer_list;
            commlib_error = gdi_setup_tls_config(true, false, &answer_list,
                                                 component_get_qualified_hostname(), 0,
                                                 resolved_host.c_str(), execd_port, tocomproc);
            if (commlib_error != CL_RETVAL_OK) {
               answer_list_output(&answer_list);
               DRETURN(commlib_error);
            }
#else
            ERROR(SFNMAX, MSG_SSL_NOT_BUILT_IN);
#endif
         }
         cl_com_create_handle(&commlib_error, communication_framework, CL_CM_CT_MESSAGE,
                              false, execd_port, CL_TCP_DEFAULT,
                              "execd_handle", 0, 0, 500);
         handle = cl_com_get_handle("execd_handle", 0);
         if (handle == nullptr) {
            ERROR(MSG_GDI_CANT_CREATE_HANDLE_TOEXECD_S, tocomproc);
            ERROR(SFNMAX, cl_get_error_text(commlib_error));
         }
      }
   }

   cl_xml_ack_type_t ack_type = CL_MIH_MAT_NAK;
   if (synchron) {
      ack_type = CL_MIH_MAT_ACK;
   }
   unsigned long dummy_mid;
   unsigned long *mid_pointer = nullptr;
   if (mid != nullptr) {
      mid_pointer = &dummy_mid;
   }

   const int ret = cl_commlib_send_message(handle, tohost, tocomproc, toid, ack_type, std::move(payload), mid_pointer,
                                           0, tag, synchron != 0);

   if (mid != nullptr) {
      *mid = dummy_mid;
   }

   DRETURN(ret);
}

/**
 * @brief Send the contents of a packbuffer as one message
 *
 * The bytes are moved from the buffer to commlib (CS-3262); the buffer keeps them only if commlib refused the
 * arguments before taking them. Either way the caller clears the buffer afterwards.
 *
 * @note MT-NOTE: gdi_send_message_pb() is MT safe (assumptions)
 *
 * @param synchron non-zero to wait until the message has been delivered
 * @param tocomproc name of the receiving component, e.g. `execd`
 * @param toid commlib id of the receiver, 0 for any
 * @param tohost host to send to
 * @param tag what the message contains
 * @param pb the payload
 * @param[out] mid receives the message id, for matching an answer
 * @return CL_RETVAL_OK on success, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::gdi_send_message_pb(int synchron, const char *tocomproc, int toid, const char *tohost,
                                            ClientServerBaseTag tag, sge_pack_buffer *pb, uint32_t *mid) {
   DENTER(GDI_LAYER);
   int ret;
   if (pb == nullptr) {
      DPRINTF("no pointer for sge_pack_buffer\n");
      ret = gdi_send_message(synchron, tocomproc, toid, tohost, tag, ocs::ByteBuffer{}, mid);
      DRETURN(ret);
   }
   ocs_gdi_trim_to_packed(pb);
   ret = gdi_send_message(synchron, tocomproc, toid, tohost, tag, std::move(pb->bytes), mid);
   DRETURN(ret);
}

/*
 *  TODO: rewrite this function
 *  NOTES
 *     MT-NOTE: gdi_receive_message() is MT safe (major assumptions!)
 *
 */
/**
 * @brief Receive one message
 *
 * The `from*` and @p tag arguments select which message to accept and
 * are overwritten with the actual sender on return; an empty string or 0
 * accepts any.
 *
 * @param[in,out] fromcommproc component to accept from, then the actual sender; a buffer of at least
 *                CL_MAXHOSTNAMELEN bytes, a message whose sender names do not fit is refused (CS-3224)
 * @param[in,out] fromid commlib id to accept from, then the actual one
 * @param[in,out] fromhost host to accept from, then the actual one; a buffer of at least CL_MAXHOSTNAMELEN bytes
 * @param[in,out] tag tag to accept, then the actual one
 * @param[out] payload receives the payload on success, moved out of the message (CS-3262); untouched otherwise
 * @param synchron non-zero to block until a message arrives
 * @return CL_RETVAL_OK on success, CL_RETVAL_READ_ERROR when the sender names do not fit, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::gdi_receive_message(char *fromcommproc, u_short *fromid, char *fromhost,
                                            ClientServerBaseTag *tag, ocs::ByteBuffer *payload, int synchron) {
   DENTER(GDI_LAYER);

   int ret;
   cl_com_handle_t *handle = nullptr;
   cl_com_message_t *message = nullptr;
   cl_com_endpoint_t *sender = nullptr;
   int use_execd_handle = 0;

   uint32_t progid = component_get_component_id();
   uint32_t sge_execd_port = bootstrap_get_sge_execd_port();

   /* CR- TODO: This is for tight integration of qrsh -inherit
 *
 *       All GDI functions normally connect to qmaster, but
 *       qrsh -inhert want's to talk to execd. A second handle
 *       is created. All gdi functions should accept a pointer
 *       to a cl_com_handle_t* handle and use this handle to
 *       send/receive messages to the correct endpoint.
 */


   if (fromcommproc[0] == '\0') {
      DEBUG("fromcommproc is empty string\n");
   }
   switch (progid) {
      case QMASTER:
      case EXECD:
         use_execd_handle = 0;
         break;
      default:
         if (strcmp(fromcommproc, to_cstr(QMASTER)) == 0) {
            use_execd_handle = 0;
         } else {
            if (fromcommproc != nullptr && fromcommproc[0] != '\0') {
               use_execd_handle = 1;
            }
         }
         break;
   }

   if (use_execd_handle == 0) {
      /* normal gdi send to qmaster */
      DEBUG("standard gdi receive message\n");
      handle = cl_com_get_handle(component_get_component_name(), 0);
   } else {
      /* we have to send a message to another component than qmaster */
      DEBUG("search handle to \"%s\"\n", fromcommproc);
      handle = cl_com_get_handle("execd_handle", 0);
      if (handle == nullptr) {
         int commlib_error = CL_RETVAL_OK;
         cl_framework_t communication_framework = CL_CT_TCP;
         DEBUG("creating handle to \"%s\"\n", fromcommproc);
         if (Bootstrap::has_security_mode(Bootstrap::BS_SEC_MODE_TLS)) {
#if defined (OCS_WITH_OPENSSL)
            DPRINTF("using communication lib with SSL framework (execd_handle)\n");
            communication_framework = CL_CT_SSL_TLS;
#else
            ERROR(SFNMAX, MSG_SSL_NOT_BUILT_IN);
#endif
         }

         cl_com_create_handle(&commlib_error, communication_framework, CL_CM_CT_MESSAGE,
                              false, (int)sge_execd_port, CL_TCP_DEFAULT,
                              "execd_handle", 0, 0, 500);
         handle = cl_com_get_handle("execd_handle", 0);
         if (handle == nullptr) {
            ERROR(MSG_GDI_CANT_CREATE_HANDLE_TOEXECD_S, fromcommproc);
            ERROR(SFNMAX, cl_get_error_text(commlib_error));
         }
      }
   }

   ret = cl_commlib_receive_message(handle, fromhost, fromcommproc, *fromid, (bool) synchron, 0, &message, &sender);

   if (ret == CL_RETVAL_CONNECTION_NOT_FOUND) {
      if (fromcommproc[0] != '\0' && fromhost[0] != '\0') {
         /* The connection was closed, reopen it */
         ret = cl_commlib_open_connection(handle, fromhost, fromcommproc, *fromid);
         INFO("reopen connection to %s,%s," sge_u32 " (1)", fromhost, fromcommproc, static_cast<uint32_t>(*fromid));
         if (ret == CL_RETVAL_OK) {
            INFO("reconnected successfully");
            ret = cl_commlib_receive_message(handle, fromhost, fromcommproc, *fromid, (bool) synchron, 0, &message,
                                             &sender);
         }
      } else {
         DEBUG("can't reopen a connection to unspecified host or commproc (1)");
      }
   }

   // a sender whose names do not fit is refused like an invalid message, nothing is handed over (CS-3224)
   if (message != nullptr && ret == CL_RETVAL_OK && !ocs_gdi_sender_names_fit(sender)) {
      ret = CL_RETVAL_READ_ERROR;
   }

   if (message != nullptr && ret == CL_RETVAL_OK) {
      *payload = std::move(message->payload);
      if (tag) {
         *tag = static_cast<ClientServerBaseTag>(message->message_tag);
      }

      if (sender != nullptr) {
         DEBUG("received from: %s,%lu\n", sender->comp_host.c_str(), sender->comp_id);
         if (fromcommproc != nullptr && fromcommproc[0] == '\0') {
            sge_strlcpy(fromcommproc, sender->comp_name.c_str(), CL_MAXHOSTNAMELEN); // fits, checked above
         }
         if (fromhost != nullptr) {
            sge_strlcpy(fromhost, sender->comp_host.c_str(), CL_MAXHOSTNAMELEN);
         }
         if (fromid != nullptr) {
            *fromid = (u_short) sender->comp_id;
         }
      }
   }

   cl_com_free_message(&message);
   cl_com_free_endpoint(&sender);

   DRETURN(ret);
}


/*---------------------------------------------------------
 *  sge_send_any_request
 *  returns 0 if ok
 *          -4 if peer is not alive or rhost == nullptr
 *          return value of gdi_send_message() for other errors
 *
 *  NOTES
 *     MT-NOTE: sge_send_gdi_request() is MT safe (assumptions)
 *
 *     The function does *not* wait until the message is actually sent!
 *---------------------------------------------------------*/
/**
 * @brief Send a packbuffer, reporting errors through an answer list
 *
 * @param synchron non-zero to wait until the message has been delivered
 * @param[out] mid receives the message id, for matching an answer
 * @param rhost host to send to
 * @param commproc name of the receiving component
 * @param id commlib id of the receiver, 0 for any
 * @param pb the payload
 * @param tag what the message contains
 * @param response_id id the answer must carry, so the sender can match it
 * @param[out] alpp receives the reason on failure
 * @param[out] connection_serial receives the serial of the commlib connection the message was queued on, 0 when
 *             unknown; may be nullptr. See cl_commlib_send_message() and cl_com_connection_refused_not_ready()
 *             (CS-3522)
 * @param[out] queued receives true once the commlib took the message, false when the send failed before; with
 *             @p synchron an error can follow for a taken message, which may have been transmitted. May be
 *             nullptr. See cl_commlib_send_message()
 * @return CL_RETVAL_OK on success, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::sge_gdi_send_any_request(int synchron, uint32_t *mid, const char *rhost,
                                                     const char *commproc, int id, sge_pack_buffer *pb,
                                                     ClientServerBaseTag tag, uint32_t response_id,
                                                     ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                                     uint64_t *connection_serial, bool *queued) {
   DENTER(TOP_LAYER);
   int i;
   cl_xml_ack_type_t ack_type = CL_MIH_MAT_NAK;
   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
   unsigned long dummy_mid = 0;
   unsigned long *mid_pointer = nullptr;
   uint32_t to_port = bootstrap_get_sge_qmaster_port();

   if (connection_serial != nullptr) {
      *connection_serial = 0;
   }
   if (queued != nullptr) {
      *queued = false;
   }

   if (rhost == nullptr) {
      answer_list_add(alpp, MSG_GDI_RHOSTISNULLFORSENDREQUEST, STATUS_ESYNTAX,
                      ANSWER_QUALITY_ERROR);
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (handle == nullptr) {
      answer_list_add(alpp, MSG_GDI_NOCOMMHANDLE, STATUS_NOCOMMD, ANSWER_QUALITY_ERROR);
      DRETURN(CL_RETVAL_HANDLE_NOT_FOUND);
   }

   if (strcmp(commproc, to_cstr(QMASTER)) == 0 && id == 1) {
      cl_com_append_known_endpoint_from_name((char *) rhost, (char *) commproc, id, (int)to_port, CL_CM_AC_DISABLED,
                                             true);
   }

   if (synchron) {
      ack_type = CL_MIH_MAT_ACK;
   }

   if (mid) {
      mid_pointer = &dummy_mid;
   }

   ocs_gdi_trim_to_packed(pb);
   i = cl_commlib_send_message(handle, rhost, commproc, id, ack_type, std::move(pb->bytes), mid_pointer, response_id,
                               tag, synchron != 0, connection_serial, queued);

   if (mid) {
      *mid = dummy_mid;
   }

   if (i != CL_RETVAL_OK) {
      answer_list_add_sprintf(alpp, STATUS_NOCOMMD, ANSWER_QUALITY_ERROR,
                              MSG_GDI_SENDMESSAGETOCOMMPROCFAILED_SSISS, (synchron ? "" : "a"), commproc, id, rhost,
                              cl_get_error_text(i));
   }

   DRETURN(i);
}


/**
 * @brief Receive one message into a packbuffer
 *
 * Like #gdi_receive_message, but hands the payload over as a packbuffer
 * and can wait for the answer to one specific request. On any return other
 * than CL_RETVAL_OK nothing is handed over: the message, its sender and a
 * partly initialised @p pb are freed here (CS-3230). MT safe.
 *
 * @param[in,out] rhost host to accept from, then the actual one; a buffer of at least CL_MAXHOSTNAMELEN
 *                bytes, a message whose sender names do not fit is refused (CS-3224)
 * @param[in,out] commproc component to accept from, then the actual one; a buffer of at least
 *                CL_MAXHOSTNAMELEN bytes
 * @param[in,out] id commlib id to accept from, then the actual one
 * @param[out] pb receives the payload
 * @param[in,out] tag tag to accept, then the actual one
 * @param synchron non-zero to block until a message arrives
 * @param for_request_mid accept only the answer to this request id, or 0 for any
 * @param[out] mid receives the id of the message received
 * @param[out] rip receives the address the sender host name resolves to, may be nullptr
 * @return CL_RETVAL_OK on success, -1 when @p rhost is nullptr, CL_RETVAL_READ_ERROR when the payload cannot be
 *         unpacked or the sender names do not fit, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::sge_gdi_get_any_request(char *rhost, char *commproc, u_short *id, sge_pack_buffer *pb,
                                                ClientServerBaseTag *tag, int synchron, uint32_t for_request_mid, uint32_t *mid,
                                                char *rip) {
   DENTER(GDI_LAYER);
   int i;
   ushort usid = 0;
   OcsReceivedMessage received;
   cl_com_message_t *&message = received.message;
   cl_com_endpoint_t *&sender = received.sender;

   PROF_START_MEASUREMENT(SGE_PROF_GDI);

   if (id) {
      usid = (ushort) *id;
   }

   if (!rhost) {
      ERROR(SFNMAX, MSG_GDI_RHOSTISNULLFORGETANYREQUEST);
      PROF_STOP_MEASUREMENT(SGE_PROF_GDI);
      DRETURN(-1);
   }

   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);

   /* TODO: do trigger or not? depends on synchron
    * TODO: Remove synchron flag from this function, it is only used for get_event_list call in event client.
            event client code should be re-written, not to use this synchron flag set to false
    */
   if (synchron == 0) {
      cl_commlib_trigger(handle, 0);
   }

   i = cl_commlib_receive_message(handle, rhost, commproc, usid, (bool) synchron, for_request_mid, &message, &sender);

   if (i == CL_RETVAL_CONNECTION_NOT_FOUND) {
      if (commproc[0] != '\0' && rhost[0] != '\0') {
         /* The connection was closed, reopen it */
         i = cl_commlib_open_connection(handle, (char *) rhost, (char *) commproc, usid);
         INFO("reopen connection to %s,%s,%d (2)", rhost, commproc, (int)usid);
         if (i == CL_RETVAL_OK) {
            INFO("reconnected successfully");
            i = cl_commlib_receive_message(handle, rhost, commproc, usid,
                                           (bool) synchron, for_request_mid,
                                           &message, &sender);
         }
      } else {
         DEBUG("can't reopen a connection to unspecified host or commproc (2)\n");
      }
   }

   if (i != CL_RETVAL_OK) {
      if (i != CL_RETVAL_NO_MESSAGE) {
         /* This if for errors */
         DPRINTF(MSG_GDI_RECEIVEMESSAGEFROMCOMMPROCFAILED_SISS, (commproc[0] ? commproc : "any"), (int) usid,
                 (commproc[0] ? commproc : "any"), cl_get_error_text(i));
      }
      // also if no message is there; received frees what commlib may have handed out
      PROF_STOP_MEASUREMENT(SGE_PROF_GDI);
      DRETURN(i);
   }

   // a sender whose names do not fit is refused like an invalid message, nothing is handed over (CS-3224)
   if (message != nullptr && !ocs_gdi_sender_names_fit(sender)) {
      PROF_STOP_MEASUREMENT(SGE_PROF_GDI);
      DRETURN(CL_RETVAL_READ_ERROR);
   }

   /* ok, we received a message */
   if (message != nullptr) {
      /* TODO: there are two cases for any and addressed communication partner, two functions are needed */
      if (sender != nullptr && id) {
         *id = (u_short) sender->comp_id;
      }
      if (tag) {
         *tag = static_cast<ClientServerBaseTag>(message->message_tag);
      }
      if (mid) {
         *mid = message->message_id;
      }

      // the payload is moved into pb (CS-3262), it belongs to pb also when its header could not be read
      i = ocs::tom::try_init_buffer_from(pb, std::move(message->payload));

      if (i != PACK_SUCCESS) {
         // nothing is handed over: the callers clear pb only on success (CS-3230)
         ocs::tom::clear_buffer(pb);
         ERROR(MSG_GDI_ERRORUNPACKINGGDIREQUEST_SSUS,
               sender != nullptr ? sender->comp_host.c_str() : "", sender != nullptr ? sender->comp_name.c_str() : "",
               sender != nullptr ? static_cast<uint32_t>(sender->comp_id) : 0U, ocs::tom::pack_error_text(i));
         PROF_STOP_MEASUREMENT(SGE_PROF_GDI);
         DRETURN(CL_RETVAL_READ_ERROR);
      }

      /* TODO: there are two cases for any and addressed communication partner, two functions are needed */
      if (sender != nullptr) {
         DEBUG("received from: %s,%ld\n", sender->comp_host.c_str(), sender->comp_id);
         if (rhost[0] == '\0') {
            // if we receive from anybody return the sender; the name fits, checked above (CS-3224)
            sge_strlcpy(rhost, sender->comp_host.c_str(), CL_MAXHOSTNAMELEN);
         }
         if (commproc[0] == '\0') {
            sge_strlcpy(commproc, sender->comp_name.c_str(), CL_MAXHOSTNAMELEN);
         }
         if (rip != nullptr) {
            /* this is the address which the host name of the sender resolves to - the commlib
             * accepts a connection only if that name is also the one which the address of the
             * connection resolves back to, unless the communication parameter
             * CL_COMMLIB_TRUST_CLIENT_HOSTNAME switches that check off */
            if (inet_ntop(AF_INET, &sender->addr, rip, INET_ADDRSTRLEN) == nullptr) {
               rip[0] = '\0';
            }
         }
      }
   }
   PROF_STOP_MEASUREMENT(SGE_PROF_GDI);
   DRETURN(CL_RETVAL_OK);
}

/**
 * @brief The name of a message tag, for logging and `qping`
 *
 * @param tag_value the tag to name
 * @return its name
 *
 * @todo tag should be of type ClientServerBaseTag
 */
const char *
ocs::gdi::ClientServerBase::to_string(unsigned long tag_value) {
   auto tag = static_cast<ClientServerBaseTag>(tag_value);

   switch (tag) {
      case TAG_NONE: return "TAG_NONE";
      case TAG_GDI_REQUEST: return "TAG_GDI_REQUEST";
      case TAG_ACK_REQUEST: return "TAG_ACK_REQUEST";
      case TAG_REPORT_REQUEST: return "TAG_REPORT_REQUEST";
      case TAG_JOB_EXECUTION: return "TAG_JOB_EXECUTION";
      case TAG_SLAVE_ALLOW: return "TAG_SLAVE_ALLOW";
      case TAG_CHANGE_TICKET: return "TAG_CHANGE_TICKET";
      case TAG_SIGJOB: return "TAG_SIGJOB";
      case TAG_SIGQUEUE: return "TAG_SIGQUEUE";
      case TAG_KILL_EXECD: return "TAG_KILL_EXECD";
      case TAG_GET_NEW_CONF: return "TAG_GET_NEW_CONF";
      case TAG_TASK_EXIT: return "TAG_TASK_EXIT";
      case TAG_FULL_LOAD_REPORT: return "TAG_FULL_LOAD_REPORT";
      case TAG_EVENT_CLIENT_EXIT: return "TAG_EVENT_CLIENT_EXIT";
      case TAG_RECONNECT_PREPARE: return "TAG_RECONNECT_PREPARE";
      default:
         break;
   }
   return "TAG_NOT_DEFINED";
}

/**
 * @brief Check and complete the sender information of a request received
 *
 * The sender's uid, gid and names travel with the packed request (from munge or the local credentials). The
 * check compares them with this host's view and corrects names that resolve differently here.
 *
 * @param pb the buffer of the request
 * @param[out] error receives the reason of a mismatch, or a note on a corrected name; its content is replaced
 * @param local_uid_gid true if the sender must run with this process' user and group, or as root
 * @param reresolve_user true to resolve the user and group names again from the ids
 * @param reresolve_supp_grp true to resolve the supplementary groups again
 * @return true if the sender information holds
 */
static bool
check_sender(sge_pack_buffer *pb, std::string &error, const bool local_uid_gid, const bool reresolve_user,
             const bool reresolve_supp_grp) {
   DENTER(TOP_LAYER);
   bool ret = true;

   // the sender must run as this process' user and group, or as root, between components such as
   // sge_qmaster and sge_execd
   if (local_uid_gid) {
      if ((pb->uid != component_get_uid() && pb->uid != 0) || (pb->gid != component_get_gid() && pb->gid != 0)) {
         error.clear();
         ocs::uti::sprintf_append(error, MSG_GDI_AUTHINFO_UIDGIDMISMATCH_UUUU, pb->uid, pb->gid, component_get_uid(),
                                  component_get_gid());
         ret = false;
      }
   }

   if (ret && reresolve_user) {
      char buffer[MAX_USER_GROUP]{};
      if (sge_uid2user(pb->uid, buffer, sizeof(buffer), MAX_NIS_RETRIES) != 0) {
         // sge_uid2user() logs the error
         error.clear();
         ocs::uti::sprintf_append(error, MSG_GDI_AUTHINFO_COULDNOTRESOLVEUSER_U, pb->uid);
         ret = false;
      } else if (strcmp(pb->username, buffer) != 0) {
         error.clear();
         ocs::uti::sprintf_append(error, MSG_GDI_AUTHINFO_CORRECTINGUSERNAME_SS, pb->username, buffer);
         sge_strlcpy(pb->username, buffer, MAX_USER_GROUP);
      }
      if (sge_gid2group(pb->gid, buffer, sizeof(buffer), MAX_NIS_RETRIES) != 0) {
         // sge_gid2group() logs the error
         error.clear();
         ocs::uti::sprintf_append(error, MSG_GDI_AUTHINFO_COULDNOTRESOLVEGROUP_U, pb->gid);
         ret = false;
      } else if (strcmp(pb->groupname, buffer) != 0) {
         error.clear();
         ocs::uti::sprintf_append(error, MSG_GDI_AUTHINFO_CORRECTINGGROUPNAME_SS, pb->groupname, buffer);
         sge_strlcpy(pb->groupname, buffer, MAX_USER_GROUP);
      }
   }

   if (ret && reresolve_supp_grp) {
      int amount;
      ocs_grp_elem_t *grp_array;
      if (ocs_get_groups(pb->username, pb->gid, &amount, &grp_array, error)) {
         ocs::uti::c_free(pb->grp_array);
         pb->grp_amount = amount;
         pb->grp_array = grp_array;
      } else {
         ret = false;
      }
   }

   DRETURN(ret);
}

/**
 * @brief re-resolve and check user information
 *
 * Calls check_sender() and reacts to the result:
 * If an error is reported this will be output as ERROR message.
 * If no error is reported but the string passed into check_sender() contains a message
 * then it is output as INFO message.
 *
 * @param pb the pack buffer containing the request and usage data
 * @param local_uid_gid only accept requests with the same uid and gid?
 * @param reresolve_user  re-resolve and correct the user and group name?
 * @param reresolve_supp_grp  re-resolve the supplementary group ids?
 * @return true if all was ok, possibly names were corrected, false on errors
 */
bool
ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(sge_pack_buffer *pb, bool local_uid_gid, bool reresolve_user,
                                                         bool reresolve_supp_grp) {
   DENTER(TOP_LAYER);
   bool ret;
   std::string error;

   ret = check_sender(pb, error, local_uid_gid, reresolve_user, reresolve_supp_grp);
   if (!ret) {
      ERROR(SFNMAX, error.c_str());
   } else if (!error.empty()) {
      INFO(SFNMAX, error.c_str());
   }

   DRETURN(ret);
}

bool
ocs::gdi::ClientServerBase::auth_info_sender_is(const sge_pack_buffer *pb, const char *prog, const char *host) {
   if (pb == nullptr || prog == nullptr || host == nullptr) {
      return false;
   }
   // the sender fields are only filled in Munge mode; empty values never match a real program/host
   return strcmp(pb->sender_name, prog) == 0 && sge_hostcmp(pb->sender_host, host) == 0;
}

bool
ocs::gdi::ClientServerBase::auth_info_sender_host_is(const sge_pack_buffer *pb, const char *host) {
   if (pb == nullptr || host == nullptr || pb->sender_host[0] == '\0') {
      return false;
   }
   // the sender host is only filled in Munge mode; an empty value never matches a real host
   return sge_hostcmp(pb->sender_host, host) == 0;
}

#if defined(OCS_WITH_OPENSSL)
/**
 * @brief Configure TLS for this endpoint
 *
 * Builds the certificate and key paths for the local component and, when
 * a client side is needed, for the peer as well. A missing client
 * certificate is not fatal: it sets the flag
 * #gdi_data_get_tls_client_cert_pending so the configuration is retried
 * on the next re-read of `act_qmaster`.
 *
 * @param needs_client true when this endpoint also acts as a TLS client
 * @param is_server true when this endpoint accepts connections
 * @param[out] answer_list receives the reason on failure
 * @param local_host host this endpoint runs on
 * @param local_port port this endpoint listens on
 * @param target_host host of the peer
 * @param target_port port of the peer
 * @param target_commproc component name of the peer
 * @return CL_RETVAL_OK on success, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::gdi_setup_tls_config(bool needs_client, bool is_server,
                                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                 const char *local_host, uint32_t local_port,
                                                 const char *target_host, uint32_t target_port, const char *target_commproc) {
   DENTER(TOP_LAYER);

   std::string error;
   if (!ocs::uti::OpenSSL::is_openssl_available() && !ocs::uti::OpenSSL::initialize(error)) {
      DPRINTF("initializing OpenSSL failed: %s\n", error.c_str());
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "initializing OpenSSL failed: %s", error.c_str()); // @todo i18n
      DRETURN(CL_RETVAL_UNKNOWN);
   }

   // set up a ssl_config to pass cert and key path to commlib
   // we must pass different certs to commlib:
   // - if we are server: use our own cert and key
   // - if we are client: use qmaster cert to verify qmaster / execd cert to verify execd in case of qrsh -inherit
   // - we might need both, e.g. for sge_execd
   // - and what if the qmaster name changes? Then we need to update the client cert.
   std::string client_cert_path;
   std::string server_cert_path;
   std::string server_key_path;
   ocs::uti::OpenSSL::build_cert_path(client_cert_path, nullptr, target_host, target_commproc);
   if (is_server) {
      const char *comp_name = component_get_component_name();
      ocs::uti::OpenSSL::build_cert_path(server_cert_path, nullptr, local_host, comp_name);
      ocs::uti::OpenSSL::build_key_path(server_key_path, nullptr, local_host, local_port, comp_name);
   }

   // If we need to act as a client to qmaster but the qmaster certificate file
   // does not yet exist on disk, defer the client TLS setup. Commlib skips
   // client context creation when the configured client cert path is empty
   // (see cl_com_setup_ssl_framework() in cl_commlib.cc). The certificate will
   // be loaded later by gdi_update_client_tls_config(), invoked from
   // gdi_get_act_master_host() on each re-read of act_qmaster while the
   // tls_client_cert_pending flag is set.
   //
   // Without this, prepare_enroll() fails when act_qmaster temporarily points
   // to an unreachable / not-yet-installed master (e.g., during failover or
   // initial install), and the 30-retry/30 s loop around prepare_enroll()
   // exhausts itself before act_qmaster can be corrected (see CS-2258).
   //
   // Only the connection to sge_qmaster can be deferred. A missing certificate of another
   // component, e.g. of the execd for qrsh -inherit, is an error (CS-3288).
   if (needs_client && !client_cert_path.empty() && !sge_is_file(client_cert_path.c_str())) {
      if (strcmp(target_commproc, to_cstr(QMASTER)) != 0) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_GDI_TLS_CERT_NOT_FOUND_SSS, client_cert_path.c_str(),
                                 target_commproc, target_host);
         DRETURN(CL_RETVAL_UNKNOWN);
      }
      WARNING(MSG_GDI_TLS_CLIENT_CERT_DEFERRED_S, client_cert_path.c_str());
      client_cert_path.clear();
      gdi_data_set_tls_client_cert_pending(true);
   }

   cl_ssl_setup_t *sec_ssl_setup_config = nullptr;
   int cl_ret = cl_com_create_ssl_setup(&sec_ssl_setup_config, CL_SSL_PEM_FILE, CL_SSL_TLS,
                                    client_cert_path.c_str(),
                                    server_cert_path.c_str(),
                                    server_key_path.c_str(),
                                    false, needs_client);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      DPRINTF("return value of cl_com_create_ssl_setup(): %s\n", cl_get_error_text(cl_ret));
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, local_host, component_get_component_name(),
                              0, target_port, cl_get_error_text(cl_ret));
      cl_com_free_ssl_setup(&sec_ssl_setup_config);
      DRETURN(cl_ret);
   }
   cl_ret = cl_com_specify_ssl_configuration(sec_ssl_setup_config);
   cl_com_free_ssl_setup(&sec_ssl_setup_config);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      DPRINTF("return value of cl_com_specify_ssl_configuration(): %s\n", cl_get_error_text(cl_ret));
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, local_host, component_get_component_name(),
                              0, target_port, cl_get_error_text(cl_ret));
      DRETURN(cl_ret);
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Retry the client TLS configuration after qmaster moved
 *
 * Called when `act_qmaster` has been re-read. Clears
 * #gdi_data_get_tls_client_cert_pending once the certificate is in place.
 *
 * @param[out] answer_list receives the reason on failure
 * @param master_host the host qmaster now runs on
 * @return CL_RETVAL_OK on success, otherwise a commlib error
 */
int
ocs::gdi::ClientServerBase::gdi_update_client_tls_config(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                         const char *master_host) {
   DENTER(TOP_LAYER);

   // openssl must already have been initialized earlier
   if (!ocs::uti::OpenSSL::is_openssl_available()) {
      // nothing ever wrote an error text here, the texts end in ": " as they did with the empty one (CS-3463)
      DPRINTF("OpenSSL is not initialized: \n");
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              SFNMAX, "OpenSSL is not initialized: "); // @todo i18n
      DRETURN(CL_RETVAL_UNKNOWN); // @todo add new commlib error code
   }

   // update up a client ssl_config to pass cert path to commlib
   std::string client_cert_path;
   ocs::uti::OpenSSL::build_cert_path(client_cert_path, nullptr, master_host, to_cstr(QMASTER));

   // If the new qmaster certificate file is not (yet) on disk, leave the
   // current client TLS configuration untouched and report failure to the
   // caller. The tls_client_cert_pending flag stays set, so the next re-read
   // of act_qmaster will retry this update.
   //
   // We have to check here because cl_commlib_handle_update_ssl_client_context()
   // always returns CL_RETVAL_OK (it only pushes an application error if
   // context creation fails) — clearing the pending flag based on its return
   // value would be a silent no-op when the file is still missing.
   if (!sge_is_file(client_cert_path.c_str())) {
      DPRINTF("qmaster client certificate file %s not yet available\n", client_cert_path.c_str());
      DRETURN(CL_RETVAL_UNKNOWN);
   }

   cl_ssl_setup_t *sec_ssl_setup_config = nullptr;
   int cl_ret = cl_com_create_ssl_setup(&sec_ssl_setup_config, CL_SSL_PEM_FILE, CL_SSL_TLS,
                                    client_cert_path.c_str(),
                                    nullptr, nullptr, true);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      DPRINTF("return value of cl_com_create_ssl_setup(): %s\n", cl_get_error_text(cl_ret));
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, "localhost", component_get_component_name(),
                              0, 0, cl_get_error_text(cl_ret));
      cl_com_free_ssl_setup(&sec_ssl_setup_config);
      DRETURN(cl_ret);
   }
   cl_ret = cl_com_update_ssl_configuration(sec_ssl_setup_config);
   cl_com_free_ssl_setup(&sec_ssl_setup_config);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      DPRINTF("return value of cl_com_update_ssl_configuration(): %s\n", cl_get_error_text(cl_ret));
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, "localhost", component_get_component_name(),
                              0, 0, cl_get_error_text(cl_ret));
      DRETURN(cl_ret);
   }

   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
   cl_ret = cl_commlib_handle_update_ssl_client_context(handle);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      DPRINTF("return value of cl_com_update_ssl_configuration(): %s\n", cl_get_error_text(cl_ret));
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, "localhost", component_get_component_name(),
                              0, 0, cl_get_error_text(cl_ret));
      DRETURN(cl_ret);
   }

   // Cert is installed; if we were deferring it (see gdi_setup_tls_config), we
   // are no longer pending.
   gdi_data_set_tls_client_cert_pending(false);

   return CL_RETVAL_OK;
}
#endif
