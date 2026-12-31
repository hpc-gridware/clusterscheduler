/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Brokering a client's reconnect to a running interactive job
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <pwd.h>
#include <unistd.h>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/ocs_ProgName.h"

#include "tom/ocs_PackCore.h"

#include "comm/lists/ocs_Errors.h"

#include "gdi/ocs_gdi_ClientServerBase.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qinstance.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_QU.h"

#include "msg_common.h"
#include "msg_qmaster.h"

#include "sge_reconnect_qmaster.h"

/**
 * @brief Generate a one-time hex token by reading 32 bytes from /dev/urandom.
 *
 * 32 random bytes → 64 hex chars + NUL.  /dev/urandom is the right entropy source
 * for cryptographic tokens on Linux and is always non-blocking after first boot.
 *
 * @param buf       Caller-allocated buffer.
 * @param buf_size  Must be >= 65.
 * @return 0 on success; -1 on I/O error or undersized buffer.
 */
static int generate_reconnect_token(char *buf, size_t buf_size) {
   if (buf == nullptr || buf_size < 65) {
      return -1;
   }

   int fd = open("/dev/urandom", O_RDONLY);
   if (fd < 0) {
      return -1;
   }

   unsigned char raw[32];
   size_t got = 0;
   while (got < sizeof(raw)) {
      ssize_t r = read(fd, raw + got, sizeof(raw) - got);
      if (r < 0) {
         if (errno == EINTR) {
            continue;
         }
         close(fd);
         return -1;
      }
      if (r == 0) {
         close(fd);
         return -1;
      }
      got += r;
   }
   close(fd);

   static const char hex[] = "0123456789abcdef";
   for (size_t i = 0; i < sizeof(raw); ++i) {
      buf[i * 2]     = hex[(raw[i] >> 4) & 0xF];
      buf[i * 2 + 1] = hex[raw[i] & 0xF];
   }
   buf[sizeof(raw) * 2] = '\0';
   return 0;
}

/**
 * @brief Handle a client "prepare reconnect" request inside qmaster.
 *
 * Called from the qmaster GDI handler for the client's RECONNECT_PREPARE request
 * (added by CS-2144 Commit 3).  Validates ownership and job state, generates a
 * one-time hex token, looks up the exec host and owner UID/GID for the job,
 * sends a TAG_RECONNECT_PREPARE message to that execd (which writes
 * reconnect.info into the active_jobs spool dir for the shepherd to pick up),
 * and returns the token + exec host back to the caller so the GDI response can
 * carry them to the client.
 *
 * Stage-2 hardening note: this Commit accepts any running job that the requester
 * owns.  A stricter "shepherd is actually waiting for a reconnect" check is
 * deferred to a hardening pass — the ownership check is the security boundary.
 *
 * @param job_id              Job ID the client wants to reconnect to.
 * @param requester_user      Username of the GDI request originator (`packet->user`).
 * @param client_host         Hostname the shepherd should connect back to.
 * @param client_port         TCP port the new client is listening on.
 * @param out_token           Caller-allocated buffer for the generated token (hex, NUL-terminated).
 * @param out_token_size      Size of out_token; must be >= 65 (64 hex chars + NUL).
 * @param out_exec_host       Caller-allocated buffer for the exec hostname.
 * @param out_exec_host_size  Size of out_exec_host buffer.
 * @param client_cred         CS-2206: the reconnecting client's commlib-server TLS
 *                            certificate (PEM), or nullptr in non-TLS mode.  Relayed
 *                            to execd so it can refresh cert.pem before the shepherd
 *                            opens the reconnect connection.
 * @param requested_suspend_remote CS-2194: the -suspend_remote option of the reconnecting
 *                            client, Ternary::Unset if it gave none.  A value that differs
 *                            from the job's is rejected: the job attribute decides.
 * @param out_suspend_remote  CS-2194: receives the job's -suspend_remote value, may be nullptr.
 * @param answer_list         Standard error list; populated on validation/lookup failure.
 * @return 0 on success; -1 on any validation, lookup, or send failure (answer_list filled).
 */
int qmaster_handle_reconnect_request(uint32_t job_id,
                                     const char *requester_user,
                                     const char *client_host,
                                     int client_port,
                                     const char *client_cred,
                                     ocs::Ternary requested_suspend_remote,
                                     char *out_token, size_t out_token_size,
                                     char *out_exec_host, size_t out_exec_host_size,
                                     ocs::Ternary *out_suspend_remote,
                                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (requester_user == nullptr || client_host == nullptr || client_port <= 0 ||
       out_token == nullptr || out_token_size < 65 ||
       out_exec_host == nullptr || out_exec_host_size == 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "invalid arguments to reconnect request for job " sge_u32, job_id);
      DRETURN(-1);
   }

   // Locate the job.
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   INFO("qmaster_handle_reconnect_request: looking up job " sge_u32 " in master_job_list with %d entries",
        job_id, static_cast<int>(master_job_list.size()));
   const auto jep = master_job_list.find_first<JB_job_number>(job_id);
   if (jep == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              "job " sge_u32 " does not exist (master_job_list has %d entries)",
                              job_id, static_cast<int>(master_job_list.size()));
      DRETURN(-1);
   }

   // Ownership check: only the job owner may reconnect.  Managers/operators are
   // intentionally NOT allowed here — reconnect attaches a new interactive client,
   // which is a privilege specific to the job owner.
   const char *owner = jep.get<JB_owner>();
   if (owner == nullptr || sge_strnullcmp(requester_user, owner) != 0) {
      answer_list_add_sprintf(answer_list, STATUS_ENOTOWNER, ANSWER_QUALITY_ERROR,
                              MSG_JOB_NOMODJOBPERMS_SU, requester_user, job_id);
      DRETURN(-1);
   }

   // CS-2194: -suspend_remote is a job attribute; a reconnect may repeat it but not change it.
   // A job without the option behaves like -suspend_remote no.
   const ocs::Ternary job_suspend_remote = ocs_job_get_suspend_remote(jep);
   const bool job_suspends = job_suspend_remote == ocs::Ternary::Yes;
   if (requested_suspend_remote != ocs::Ternary::Unset &&
       (requested_suspend_remote == ocs::Ternary::Yes) != job_suspends) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "-suspend_remote %s conflicts with -suspend_remote %s%s of job " sge_u32
                              ", the value of the job cannot be changed by a reconnect",
                              job_suspends ? "no" : "yes", job_suspends ? "yes" : "no",
                              job_suspend_remote == ocs::Ternary::Unset ? " (the default)" : "", job_id);
      DRETURN(-1);
   }
   if (out_suspend_remote != nullptr) {
      *out_suspend_remote = job_suspend_remote;
   }

   // Find the running ja_task and its exec host.  Reconnect only applies to a job
   // that has been dispatched; the master queue gives us the exec host.
   const auto jatep = jep.get<JB_ja_tasks>().front();
   if (jatep == nullptr || jatep.get<JAT_master_queue>() == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "job " sge_u32 " is not currently dispatched", job_id);
      DRETURN(-1);
   }

   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   const ocs::tom::ConstElement<ocs::tom::QU> qinstance =
           cqueue_list_locate_qinstance(master_cqueue_list, jatep.get<JAT_master_queue>());
   if (qinstance == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "could not locate master queue for job " sge_u32, job_id);
      DRETURN(-1);
   }
   const char *exec_host = qinstance.get<QU_qhostname>();
   if (exec_host == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "could not determine exec host for job " sge_u32, job_id);
      DRETURN(-1);
   }

   // Resolve owner → uid/gid via the local passwd database.  This matches the existing
   // OCS assumption that uid/gid mapping is consistent across submit/exec hosts (NIS,
   // LDAP, or shared /etc/passwd).  If the job uses MUNGE id mapping the resolution
   // happens on the exec host via the same uid the shepherd already runs under.
   // getpwnam() keeps its result in a static buffer shared by all threads of qmaster (CS-3405); one attempt only,
   // the worker holds the global lock and must not wait for a name service that does not answer
   uid_t owner_uid = 0;
   gid_t owner_gid = 0;
   if (sge_user2uid(owner, &owner_uid, &owner_gid, 1) != 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "could not resolve owner %s of job " sge_u32, owner, job_id);
      DRETURN(-1);
   }

   // Generate the one-time token AFTER all validation so we don't burn entropy on
   // requests that won't proceed.
   if (generate_reconnect_token(out_token, out_token_size) != 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "failed to generate reconnect token (open /dev/urandom failed)");
      DRETURN(-1);
   }

   // Copy exec_host to the caller's output buffer before we kick off the async send;
   // the master_cqueue_list pointer can be invalidated by subsequent mutations.
   snprintf(out_exec_host, out_exec_host_size, "%s", exec_host);

   uint32_t ja_task_id = jatep.get<JAT_task_number>();

   int rc = sge_qmaster_send_reconnect_prepare(job_id, ja_task_id, out_exec_host,
                                               client_host, client_port,
                                               out_token, owner_uid, owner_gid,
                                               client_cred);
   if (rc != 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "failed to relay reconnect request to execd %s (rc=%d)", out_exec_host, rc);
      // Wipe the token from the output buffer so a misbehaving caller can't use a
      // token that the execd never received.
      out_token[0] = '\0';
      DRETURN(-1);
   }

   INFO("qmaster_handle_reconnect_request: job " sge_u32 ".%u brokered to execd %s for client %s:%d (token redacted)",
        job_id, ja_task_id, out_exec_host, client_host, client_port);
   DRETURN(0);
}

/**
 * @brief Send a TAG_RECONNECT_PREPARE message from qmaster to the execd that runs a job.
 *
 * Part of the IJS session-reconnect broker (CS-2143).  The qmaster GDI handler for the
 * client's RECONNECT_PREPARE request (added by Stage 3 / CS-2144) calls this helper to
 * relay the reconnect info to the right execd; the execd's dispatcher routes the message
 * to do_reconnect_prepare(), which writes reconnect.info into the job's spool dir for the
 * waiting shepherd's polling loop to find.
 *
 * Wire format packed into the message buffer (matches do_reconnect_prepare's unpacker):
 *   job_id        (uint32, put_uint32)
 *   ja_task_id    (uint32, put_uint32)
 *   client_host   (string, put_str)
 *   client_port   (uint32, put_uint32)
 *   token         (string, put_str)
 *   owner_uid     (uint32, put_uint32)
 *   owner_gid     (uint32, put_uint32)
 *   client_cred   (string, put_str) - CS-2206: reconnect client's TLS cert (PEM),
 *                 empty string in non-TLS mode
 *
 * The send is asynchronous (synchron=0); no reply is expected.  Errors at the commlib
 * layer are logged and returned to the caller.
 *
 * @param job_id        Job ID.
 * @param ja_task_id    Array task ID (0 for non-array jobs).
 * @param exec_host     Hostname of the execd that runs the job.
 * @param client_host   Hostname the shepherd should connect to.
 * @param client_port   TCP port the new client is listening on.
 * @param token         One-time reconnect token.
 * @param owner_uid     UID of the job owner.
 * @param owner_gid     GID of the job owner.
 * @param client_cred   CS-2206: reconnecting client's commlib-server TLS cert (PEM),
 *                       or nullptr/empty in non-TLS mode.
 * @return 0 on success; a commlib error code (>0) on send failure; -1 on packing failure.
 */
int sge_qmaster_send_reconnect_prepare(uint32_t job_id, uint32_t ja_task_id,
                                       const char *exec_host,
                                       const char *client_host, int client_port,
                                       const char *token,
                                       uid_t owner_uid, gid_t owner_gid,
                                       const char *client_cred) {
   DENTER(TOP_LAYER);

   if (exec_host == nullptr || client_host == nullptr || token == nullptr || client_port <= 0) {
      ERROR("sge_qmaster_send_reconnect_prepare: invalid arguments");
      DRETURN(-1);
   }

   // CS-2206: PEM certs are ~1-2 KB; start the buffer large enough (packbuffer
   // also grows on demand, but avoid needless reallocs).
   sge_pack_buffer pb;
   if (ocs::tom::try_init_buffer(&pb, 4096) != PACK_SUCCESS) {
      ERROR("sge_qmaster_send_reconnect_prepare: init_packbuffer failed");
      DRETURN(-1);
   }

   // Order must match do_reconnect_prepare()'s unpacker exactly.
   // client_cred is the CS-2206 reconnect TLS certificate; empty string when
   // running without TLS so the wire format stays fixed.
   if (ocs::tom::try_put_uint32(&pb, job_id)                != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(&pb, ja_task_id)            != PACK_SUCCESS ||
       ocs::tom::try_put_str(&pb, client_host)              != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(&pb, (uint32_t)client_port) != PACK_SUCCESS ||
       ocs::tom::try_put_str(&pb, token)                    != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(&pb, (uint32_t)owner_uid)   != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(&pb, (uint32_t)owner_gid)   != PACK_SUCCESS ||
       ocs::tom::try_put_str(&pb, client_cred != nullptr ? client_cred : "") != PACK_SUCCESS) {
      ERROR("sge_qmaster_send_reconnect_prepare: pack failed");
      ocs::tom::clear_buffer(&pb);
      DRETURN(-1);
   }

   const char *pnm = to_cstr(EXECD);
   uint32_t mid = 0;
   int rc = ocs::gdi::ClientServerBase::gdi_send_message_pb(
               0,                  // synchron — fire-and-forget
               pnm, 1, exec_host,
               ocs::gdi::ClientServerBase::TAG_RECONNECT_PREPARE,
               &pb, &mid);
   ocs::tom::clear_buffer(&pb);

   // gdi_send_message_pb returns CL_RETVAL_OK (== 1000) on success, not 0.
   if (rc != CL_RETVAL_OK) {
      ERROR("sge_qmaster_send_reconnect_prepare: gdi_send_message_pb to %s failed: %d", exec_host, rc);
      DRETURN(rc);
   }

   INFO("sge_qmaster_send_reconnect_prepare: sent TAG_RECONNECT_PREPARE to %s for job " sge_u32 "." sge_u32
        " (client=%s:%d, token redacted)",
        exec_host, job_id, ja_task_id, client_host, client_port);
   DRETURN(0);
}
