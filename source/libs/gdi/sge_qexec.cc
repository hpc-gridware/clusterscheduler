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
 * @brief Starting and controlling remote tasks of a parallel job
 */
#include <cstdio>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <sys/wait.h>
#include <cerrno>
#include <string>

#include "comm/cl_commlib.h"

#include "tom/ocs_Types.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_PackBuffer.h"

#include "uti/ocs_Bits.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"

#include "gdi/sge_qexec.h"
#include "gdi/msg_gdilib.h"

#include "sgeobj/sge_pe_task.h"
#include "sgeobj/tom/ocs_tom_RT.h"
#include "sgeobj/tom/ocs_tom_PETR.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "msg_common.h"

#include <ocs_gdi_ClientServerBase.h>

/// The remote tasks started by sge_qexecve() (RT); a process-lifetime list held raw, read through checked handles
static ocs::tom::ListData *remote_task_list = nullptr;
/// The reason the last sge_qexecve()/sge_qwaittid() call failed, returned by qexec_last_err()
static std::string lasterror;

/**
 * @brief The remote task list, through a checked non-owning handle
 * @return the handle on the list, empty while no task was started
 */
static ocs::tom::List<ocs::tom::RT>
remote_tasks() {
   return ocs::tom::List<ocs::tom::RT>(remote_task_list);
}

static int rcv_from_execd(int options, ocs::gdi::ClientServerBase::ClientServerBaseTag tag);

/// `rcv_from_execd()` option: block until a message arrives
#define OPT_SYNCHRON 1

/**
 * @brief The reason the last qexec call failed
 * @return a copy of the message, empty if no call has failed yet
 *
 * @note MT-NOTE: qexec_last_err() is not MT safe
 */
std::string
qexec_last_err() {
   return lasterror;
}

/**
 * @brief Start a task in a tightly integrated par. job
 *
 * Starts a task in a tightly integrated job.
 * Builds a job object describing the task,
 * connects to the commd on the targeted execution host,
 * deliveres the job object and waits for an answer.
 * The answer from the execution daemon on the execution host
 * contains a task id that is returned to the caller of the function.
 *
 * JOB_ID and SGE_TASK_ID of the environment are parsed strictly (CS-3423): text after the number is an error.
 *
 * @param hostname name of the host on which to start the task
 * @param queuename queue to start the task in, or nullptr to let qmaster choose
 * @param cwd working directory for the task, or nullptr for the job's
 * @param environment list containing environment variable settings for the task that override the default
 *        environment (VA), may be an empty handle
 * @param path_aliases optional a path alias list (PA), may be an empty handle
 * @param cert the security credential to pass to the execution host, or nullptr
 *
 * @return the task id, if the task can be executed, a value <= 0 indicates an error.
 *
 * @note MT-NOTE: sge_qexecve() is not MT safe
 */
sge_tid_t
sge_qexecve(const char *hostname, const char *queuename, const char *cwd,
            const ocs::tom::ConstList<ocs::tom::VA> environment, const ocs::tom::ConstList<ocs::tom::PA> path_aliases,
            const char *cert) {
   DENTER(TOP_LAYER);

   char myname[MAX_USER_GROUP];
   const char *s;
   int ret;
   sge_pack_buffer pb;
   uint32_t jobid, jataskid;
   uint32_t dummymid = 0;
   const char *env_var_name = "SGE_TASK_ID";

   if (hostname == nullptr) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_INVALIDPARAMETER_SS, "sge_qexecve", "hostname");
      DRETURN(nullptr);
   }

   /* resolve user */
   uid_t uid = getuid();
   if (sge_uid2user(uid, myname, sizeof(myname), MAX_NIS_RETRIES)) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_RESOLVINGUIDTOUSERNAMEFAILED_IS, uid, ocs_strerror(errno));
      DRETURN(nullptr);
   }

   if ((s = getenv("JOB_ID")) == nullptr) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_MISSINGINENVIRONMENT_S, "JOB_ID");
      DRETURN(nullptr);
   }

   if (!ocs::uti::parse_number(s, jobid)) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_STRINGISINVALID_SS, s, "JOB_ID");
      DRETURN(nullptr);
   }

   if ((s = getenv(env_var_name)) != nullptr) {
      if (strcmp(s, "undefined") == 0) {
         jataskid = 1;
      } else {
         if (!ocs::uti::parse_number(s, jataskid)) {
            ocs::uti::sprintf_assign(lasterror, MSG_GDI_STRINGISINVALID_SS, s, env_var_name);
            DRETURN(nullptr);
         }
      }
   } else {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_MISSINGINENVIRONMENT_S, env_var_name);
      DRETURN(nullptr);
   }

   /* ---- build up pe task request structure (see gdilib/sge_petaskL.h) */
   auto petrep = ocs::tom::ElementPtr<ocs::tom::PETR>::create();

   petrep->set<PETR_jobid>(jobid);
   petrep->set<PETR_jataskid>(jataskid);
   petrep->set<PETR_owner>(myname);
   petrep->set<PETR_submission_time>(sge_get_gmt64());

   if (cwd != nullptr) {
      petrep->set<PETR_cwd>(cwd);
   }

   if (environment) {
      petrep->set<PETR_environment>(environment.clone("environment"));
   }

   if (path_aliases) {
      petrep->set<PETR_path_aliases>(path_aliases.clone("path_aliases"));
   }

#if defined(OCS_WITH_OPENSSL)
   if (cert != nullptr) {
      petrep->set<PETR_cred>(cert);
   }
#endif

   if (queuename != nullptr) {
      petrep->set<PETR_queuename>(queuename);
   }

   /* CS-2375: the qrsh -inherit task delivery to the execd is a single
    * synchronous send. When a massively parallel tightly-integrated job starts
    * many tasks at once, the freshly (auto-)opened connection to the master-host
    * execd may not have completed its handshake by the time the send fires, so
    * cl_commlib_append_message_to_connection() rejects it with
    * CL_RETVAL_SEND_ERROR (connection not yet in CL_COM_WORK) or
    * CL_RETVAL_CONNECTION_NOT_FOUND. Both are *pre-transmit* failures - the task
    * was never queued, so retrying cannot double-start it. Retry a few times,
    * driving the (single-threaded client) commlib between attempts so the
    * connection can progress to CL_COM_WORK. */
   {
      constexpr int task_send_max_attempts = 10;
      cl_com_handle_t *execd_handle = nullptr;

      for (int attempt = 0; attempt < task_send_max_attempts; attempt++) {
         if (ocs::tom::try_init_buffer(&pb, 1024) != PACK_SUCCESS) {
            petrep.reset();
            ocs::uti::sprintf_assign(lasterror, SFN, MSG_GDI_OUTOFMEMORY);
            DRETURN(nullptr);
         }

         /* gdi_send_message_pb() consumes (frees) the packed buffer on every
          * attempt, so re-pack the task delivery for each try. */
         // CS-3186: a task that cannot be packed is not sent - a truncated one would be sent otherwise
         try {
            petrep->pack(pb);
         } catch (const ocs::tom::PackException &e) {
            ocs::tom::clear_buffer(&pb);
            petrep.reset();
            ocs::uti::sprintf_assign(lasterror, MSG_GDI_SENDTASKTOEXECDFAILED_SS, hostname,
                                     ocs::tom::pack_error_text(e.code()));
            DRETURN(nullptr);
         }

         ret = ocs::gdi::ClientServerBase::gdi_send_message_pb(1, to_cstr(EXECD), 1, hostname,
                                                           ocs::gdi::ClientServerBase::TAG_JOB_EXECUTION, &pb, &dummymid);

         ocs::tom::clear_buffer(&pb);

         if (ret == CL_RETVAL_OK ||
             (ret != CL_RETVAL_SEND_ERROR && ret != CL_RETVAL_CONNECTION_NOT_FOUND)) {
            break;   /* delivered, or a non-transient error that retrying won't help */
         }

         /* transient: let the opening connection make progress, then back off */
         if (execd_handle == nullptr) {
            execd_handle = cl_com_get_handle("execd_handle", 0);
         }
         if (execd_handle != nullptr) {
            cl_commlib_trigger(execd_handle, 1);
         }
         sge_usleep(100000);   /* 100 ms */
      }

      petrep.reset();

      if (ret != CL_RETVAL_OK) {
         ocs::uti::sprintf_assign(lasterror, MSG_GDI_SENDTASKTOEXECDFAILED_SS, hostname, ocs::comm::error_text(ret));
         DRETURN(nullptr);
      }
   }

   /* add list into our remote task list */
   // the list is created with the first task, as the free emplace_back() did
   if (remote_task_list == nullptr) {
      remote_task_list = ocs::tom::ListPtr<ocs::tom::RT>::create("").release();
   }
   ocs::tom::Element<ocs::tom::RT> rt = remote_tasks().emplace_back<RT_tid>(OCS_PE_TASK_ID_NONE);
   rt.set<RT_hostname>(ocs::tom::Host(hostname));
   rt.set<RT_state>(RT_STATE_WAIT4ACK);

   rcv_from_execd(OPT_SYNCHRON, ocs::gdi::ClientServerBase::TAG_JOB_EXECUTION);

   auto tid = (sge_tid_t) rt.get<RT_tid>();

   if (strcmp(tid, OCS_PE_TASK_ID_NONE) == 0) {
      tid = nullptr;
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_EXECDONHOSTDIDNTACCEPTTASK_S, hostname);
   }

   /* now close message to execd */
   cl_commlib_shutdown_handle(cl_com_get_handle("execd_handle", 0), false);

   DRETURN(tid);
}

/**
 * @brief Wait for a remote task started with #sge_qexecve
 *
 * @param tid the task to wait for, or nullptr for any
 * @param[out] status receives the task's exit status, may be nullptr
 * @param options 0 to block, or `WNOHANG` to return immediately
 * @return 0 when a task was reaped or, with `WNOHANG`, no message was pending; -1 on an error
 *         (qexec_last_err() returns the reason)
 *
 * @note MT-NOTE: sge_qwaittid() is not MT safe
 */
int sge_qwaittid(sge_tid_t tid, int *status, int options) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::RT> rt = nullptr;
   int ret, rcv_opt = 0;

   if (!(options & WNOHANG))
      rcv_opt = ocs::uti::set_bits(rcv_opt, OPT_SYNCHRON);

   if (tid != nullptr && !(rt = remote_tasks().find_first<RT_tid>(tid))) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_TASKNOTEXIST_S, tid);
      DRETURN(-1);
   }

   while ((rt && /* definite one searched */
           rt.get<RT_state>() != RT_STATE_EXITED && /* not exited */
           rt.get<RT_state>() == RT_STATE_WAIT4ACK) /* waiting for ack */
          || (!rt && /* anybody searched */
              !remote_tasks().find_first<RT_state>(RT_STATE_EXITED) && /* none exited */
              remote_tasks().find_first<RT_state>(RT_STATE_WAIT4ACK))) /* but one is waiting for ack */ {
      /* wait for incoming messeges about exited tasks */
      if ((ret = rcv_from_execd(rcv_opt, ocs::gdi::ClientServerBase::TAG_TASK_EXIT))) {
         DRETURN((ret < 0) ? -1 : 0);
      }
   }

   if (status)
      *status = (int)rt.get<RT_status>();
   rt.set<RT_state>(RT_STATE_WAITED);

   DRETURN(0);
}

/**
 * @brief Receive one message from an execd about a remote task and record it in the remote task list
 *
 * A task exit message marks the task as exited with its exit status; a job
 * execution message gives the task that was started without an id its id.
 *
 * @note MT-NOTE: rcv_from_execd() is not MT safe
 *
 * @param options OPT_SYNCHRON to wait for a message
 * @param tag the tag of the message to receive
 * @return 0 if a task was reaped cleanly, 1 if there was no message (asynchronous mode), -1 on an error
 *         (qexec_last_err() returns the reason)
 */
static int rcv_from_execd(int options, ocs::gdi::ClientServerBase::ClientServerBaseTag tag) {
   DENTER(TOP_LAYER);

   int ret;
   ocs::ByteBuffer msg;
   sge_pack_buffer pb;
   u_short from_id;
   char host[1024];

   ocs::tom::Element<ocs::tom::RT> rt_rcv;
   uint32_t exit_status = 0;
   sge_tid_t tid_raw = nullptr;

   host[0] = '\0';
   from_id = 1;
   do {
      char component_name[1024];
      sge_strlcpy(component_name, to_cstr(EXECD), sizeof(component_name));

      ret = ocs::gdi::ClientServerBase::gdi_receive_message(component_name, &from_id, host,
                                                        &tag, &msg, ocs::uti::has_all(options, OPT_SYNCHRON) ? 1 : 0);

      if (ret != CL_RETVAL_OK && ret != CL_RETVAL_SYNC_RECEIVE_TIMEOUT) {
         ocs::uti::sprintf_assign(lasterror, MSG_GDI_MESSAGERECEIVEFAILED_SI, ocs::comm::error_text(ret), ret);
         DRETURN(-1);
      }
   } while (ocs::uti::has_all(options, OPT_SYNCHRON) && ret == CL_RETVAL_SYNC_RECEIVE_TIMEOUT);

   if (ret == CL_RETVAL_SYNC_RECEIVE_TIMEOUT) {
      DRETURN(1);
   }

   ret = ocs::tom::try_init_buffer_from(&pb, std::move(msg));
   if (ret != PACK_SUCCESS) {
      ocs::uti::sprintf_assign(lasterror, MSG_GDI_ERRORUNPACKINGGDIREQUEST_SSUS, host, to_cstr(EXECD), from_id,
                               ocs::tom::pack_error_text(ret));
      DRETURN(-1);
   }

   switch (tag) {
      case ocs::gdi::ClientServerBase::TAG_TASK_EXIT:
         ocs::tom::try_get_str(&pb, &tid_raw);
         ocs::tom::try_get_uint32(&pb, &exit_status);
         break;
      case ocs::gdi::ClientServerBase::TAG_JOB_EXECUTION:
         ocs::tom::try_get_str(&pb, &tid_raw);
         break;
      default:
         break;
   }
   // try_get_str() returns malloc() memory
   const ocs::uti::c_ptr<char> tid{tid_raw};

   ocs::tom::clear_buffer(&pb);

   switch (tag) {
      case ocs::gdi::ClientServerBase::TAG_TASK_EXIT:
         /* change state in exited task */
         if (!(rt_rcv = remote_tasks().find_first<RT_tid>(tid.get()))) {
            ocs::uti::sprintf_assign(lasterror, MSG_GDI_TASKNOTFOUND_S, tid.get());
            DRETURN(-1);
         }

         rt_rcv.set<RT_status>(exit_status);
         rt_rcv.set<RT_state>(RT_STATE_EXITED);
         break;

      case ocs::gdi::ClientServerBase::TAG_JOB_EXECUTION:
         /* search task without taskid */
         if (!(rt_rcv = remote_tasks().find_first<RT_tid>(OCS_PE_TASK_ID_NONE))) {
            ocs::uti::sprintf_assign(lasterror, MSG_GDI_TASKNOTFOUNDNOIDGIVEN_S, tid.get());
            DRETURN(-1);
         }
         rt_rcv.set<RT_tid>(tid.get());
         break;

      default:
         break;
   }

   DRETURN(0);
}

