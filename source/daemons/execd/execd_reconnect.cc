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
 * @brief The one-time token a shepherd uses to reconnect to its execution daemon
 */

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "tom/ocs_PackCore.h"

#include "execd_reconnect.h"

/**
 * @brief Write the reconnect.info file into a job's active_jobs spool directory.
 *
 * Used by the IJS session-reconnect flow (CS-2118 family) to relay a one-time reconnect
 * endpoint and token from qmaster to the waiting shepherd.  The shepherd polls for this
 * file during its grace period; when it appears, the shepherd attempts a new commlib
 * connection back to {host, port} and authenticates with the token.
 *
 * The file is written atomically (write-temp + rename), with mode 0600 and ownership
 * chowned to the supplied job owner so the shepherd (running as the job owner) can
 * read it but other local users cannot.  The token is sensitive — never relax the mode.
 *
 * File format (one key=value per line, trailing newline):
 *   host=`<hostname>`
 *   port=`<integer>`
 *   token=`<one-time token, opaque to execd>`
 *
 * @param job_id      Job ID (as used by ocs_active_job_file_path).
 * @param ja_task_id  Array task ID (0 for non-array jobs).
 * @param pe_task_id  PE task ID (nullptr for non-PE-task contexts).
 * @param host        Client hostname the shepherd should connect to.
 * @param port        TCP port the client is listening on.
 * @param token       One-time token; the shepherd will present this back to the client.
 * @param owner_uid   UID of the job owner.
 * @param owner_gid   GID of the job owner.
 * @return 0 on success, -1 on any I/O error (logged via ERROR).
 */
int execd_write_reconnect_info(uint32_t job_id, uint32_t ja_task_id, const char *pe_task_id,
                               const char *host, int port, const char *token,
                               uid_t owner_uid, gid_t owner_gid) {
   DENTER(TOP_LAYER);

   if (host == nullptr || token == nullptr || port <= 0) {
      ERROR("execd_write_reconnect_info: invalid arguments (host=%s port=%d token=%s)",
            host != nullptr ? host : "<nullptr>", port,
            token != nullptr ? "<set>" : "<nullptr>");
      DRETURN(-1);
   }

   // Resolve $EXECD_SPOOL/<host>/active_jobs/<job_id>.<task_id>/reconnect.info{,.tmp}.
   const std::string final_path = ocs_active_job_file_path(job_id, ja_task_id, pe_task_id, "reconnect.info");
   const std::string tmp_path = ocs_active_job_file_path(job_id, ja_task_id, pe_task_id, "reconnect.info.tmp");

   const char *final_str = final_path.c_str();
   const char *tmp_str   = tmp_path.c_str();

   // Atomic write: create the .tmp file mode 0600, write contents, fsync, then rename.
   // Pre-existing .tmp leftovers from a crashed previous write must be removed first
   // so O_EXCL would otherwise fail; explicit unlink is simpler than O_TRUNC because
   // we never want to overwrite a file with the wrong ownership.
   unlink(tmp_str);

   int fd = open(tmp_str, O_WRONLY | O_CREAT | O_EXCL, 0600);
   if (fd < 0) {
      ERROR("execd_write_reconnect_info: open(%s) failed: %s", tmp_str, ocs_strerror(errno));
      DRETURN(-1);
   }

   // The token is opaque to execd; just byte-pass it.  Reject embedded newlines
   // so the on-disk format stays one-key-per-line and trivially parseable.
   if (strchr(host, '\n') != nullptr || strchr(token, '\n') != nullptr) {
      ERROR("execd_write_reconnect_info: host or token contains a newline; refusing to write");
      close(fd);
      unlink(tmp_str);
      DRETURN(-1);
   }

   char buf[1024];
   int n = snprintf(buf, sizeof(buf), "host=%s\nport=%d\ntoken=%s\n", host, port, token);
   if (n <= 0 || (size_t)n >= sizeof(buf)) {
      ERROR("execd_write_reconnect_info: formatted contents exceed buffer (n=%d)", n);
      close(fd);
      unlink(tmp_str);
      DRETURN(-1);
   }

   ssize_t total = 0;
   while (total < n) {
      ssize_t w = write(fd, buf + total, (size_t)(n - total));
      if (w < 0) {
         if (errno == EINTR) {
            continue;
         }
         ERROR("execd_write_reconnect_info: write(%s) failed: %s", tmp_str, ocs_strerror(errno));
         close(fd);
         unlink(tmp_str);
         DRETURN(-1);
      }
      total += w;
   }

   if (fsync(fd) != 0) {
      ERROR("execd_write_reconnect_info: fsync(%s) failed: %s", tmp_str, ocs_strerror(errno));
      close(fd);
      unlink(tmp_str);
      DRETURN(-1);
   }
   close(fd);

   // The shepherd reads this file as the job owner.  execd writes as root, so we must
   // chown to the job owner; without this the shepherd's fopen() returns EACCES.
   if (chown(tmp_str, owner_uid, owner_gid) != 0) {
      ERROR("execd_write_reconnect_info: chown(%s, %d, %d) failed: %s",
            tmp_str, (int)owner_uid, (int)owner_gid, ocs_strerror(errno));
      unlink(tmp_str);
      DRETURN(-1);
   }

   // rename() is atomic on POSIX filesystems: the shepherd either sees no file
   // or a fully-written, correctly-permissioned one.
   if (rename(tmp_str, final_str) != 0) {
      ERROR("execd_write_reconnect_info: rename(%s -> %s) failed: %s",
            tmp_str, final_str, ocs_strerror(errno));
      unlink(tmp_str);
      DRETURN(-1);
   }

   INFO("execd_write_reconnect_info: wrote %s (host=%s port=%d, token redacted)",
        final_str, host, port);
   DRETURN(0);
}

/**
 * @brief CS-2206: (re)write the job's cert.pem with the reconnecting client's
 *        TLS certificate before reconnect.info is published.
 *
 * Under TLS the shepherd authenticates the client's commlib server with the
 * certificate in active_jobs/<job>.<task>/cert.pem, which execd wrote at job
 * start from the ORIGINAL client.  A `qrsh -reconnect` client generated its own
 * certificate, so cert.pem must be replaced with it (and made readable by the
 * job owner, since the shepherd reads it as that user mid-job) or the reconnect
 * TLS handshake fails.  Atomic write + chown + rename, mirroring
 * execd_write_reconnect_info().  No-op when cred is empty (non-TLS mode).
 *
 * @param job_id      Job ID (as used by ocs_active_job_file_path).
 * @param ja_task_id  Array task ID (0 for non-array jobs).
 * @param pe_task_id  PE task ID (nullptr for non-PE-task contexts).
 * @param cred        The certificate of the reconnecting client; nullptr or empty in non-TLS mode.
 * @param owner_uid   UID of the job owner, who gets the file.
 * @param owner_gid   GID of the job owner.
 * @return 0 on success or when there is nothing to do; -1 on I/O error.
 */
static int execd_write_reconnect_cert(uint32_t job_id, uint32_t ja_task_id,
                                      const char *pe_task_id, const char *cred,
                                      uid_t owner_uid, gid_t owner_gid) {
   DENTER(TOP_LAYER);

   if (cred == nullptr || *cred == '\0') {
      DRETURN(0);   // non-TLS mode: nothing to write
   }

   const std::string final_path = ocs_active_job_file_path(job_id, ja_task_id, pe_task_id, "cert.pem");
   const std::string tmp_path = ocs_active_job_file_path(job_id, ja_task_id, pe_task_id, "cert.pem.tmp");
   const char *final_str = final_path.c_str();
   const char *tmp_str   = tmp_path.c_str();

   unlink(tmp_str);
   int fd = open(tmp_str, O_WRONLY | O_CREAT | O_EXCL, 0600);
   if (fd < 0) {
      ERROR("execd_write_reconnect_cert: open(%s) failed: %s", tmp_str, ocs_strerror(errno));
      DRETURN(-1);
   }

   size_t len = strlen(cred);
   ssize_t total = 0;
   while ((size_t)total < len) {
      ssize_t w = write(fd, cred + total, len - (size_t)total);
      if (w < 0) {
         if (errno == EINTR) {
            continue;
         }
         ERROR("execd_write_reconnect_cert: write(%s) failed: %s", tmp_str, ocs_strerror(errno));
         close(fd);
         unlink(tmp_str);
         DRETURN(-1);
      }
      total += w;
   }
   if (fsync(fd) != 0) {
      ERROR("execd_write_reconnect_cert: fsync(%s) failed: %s", tmp_str, ocs_strerror(errno));
      close(fd);
      unlink(tmp_str);
      DRETURN(-1);
   }
   close(fd);

   // The shepherd reads cert.pem as the job owner during the reconnect grace
   // period, so it must be owner-readable (execd runs as root).
   if (chown(tmp_str, owner_uid, owner_gid) != 0) {
      ERROR("execd_write_reconnect_cert: chown(%s, %d, %d) failed: %s",
            tmp_str, (int)owner_uid, (int)owner_gid, ocs_strerror(errno));
      unlink(tmp_str);
      DRETURN(-1);
   }
   if (rename(tmp_str, final_str) != 0) {
      ERROR("execd_write_reconnect_cert: rename(%s -> %s) failed: %s",
            tmp_str, final_str, ocs_strerror(errno));
      unlink(tmp_str);
      DRETURN(-1);
   }

   INFO("execd_write_reconnect_cert: refreshed %s with reconnect client certificate", final_str);
   DRETURN(0);
}

/**
 * @brief Dispatcher handler for TAG_RECONNECT_PREPARE messages from qmaster.
 *
 * Wire format unpacked from the message buffer (in this exact order):
 *   job_id        (uint32, put_uint32)
 *   ja_task_id    (uint32, put_uint32)
 *   host          (string, put_str)
 *   port          (uint32, put_uint32)
 *   token         (string, put_str)
 *   owner_uid     (uint32, put_uint32)
 *   owner_gid     (uint32, put_uint32)
 *
 * Calls execd_write_reconnect_info() with the unpacked fields.  No reply is
 * sent — the qmaster broker treats this as fire-and-forget; the shepherd's
 * polling loop is the side that observes success or failure.
 *
 * @param aMsg The struct_msg_t produced by the dispatcher; aMsg->buf is the
 *   packed body of the message.
 * @return 0 on success, -1 on unpacking failure or writer error.
 */
int do_reconnect_prepare(ocs::gdi::ClientServerBase::struct_msg_t *aMsg) {
   DENTER(TOP_LAYER);

   uint32_t job_id     = 0;
   uint32_t ja_task_id = 0;
   char    *host_raw   = nullptr;
   uint32_t port       = 0;
   char    *token_raw  = nullptr;
   uint32_t owner_uid  = 0;
   uint32_t owner_gid  = 0;
   char    *cred_raw   = nullptr;   // CS-2206

   const bool unpacked = ocs::tom::try_get_uint32(&(aMsg->buf), &job_id) == 0 &&
                         ocs::tom::try_get_uint32(&(aMsg->buf), &ja_task_id) == 0 &&
                         ocs::tom::try_get_str(&(aMsg->buf), &host_raw) == 0 &&
                         ocs::tom::try_get_uint32(&(aMsg->buf), &port) == 0 &&
                         ocs::tom::try_get_str(&(aMsg->buf), &token_raw) == 0 &&
                         ocs::tom::try_get_uint32(&(aMsg->buf), &owner_uid) == 0 &&
                         ocs::tom::try_get_uint32(&(aMsg->buf), &owner_gid) == 0 &&
                         ocs::tom::try_get_str(&(aMsg->buf), &cred_raw) == 0;
   // try_get_str() returns malloc() memory, also the strings read before a failing field
   const ocs::uti::c_ptr<char> host{host_raw};
   const ocs::uti::c_ptr<char> token{token_raw};
   const ocs::uti::c_ptr<char> cred{cred_raw};
   if (!unpacked) {
      ERROR("do_reconnect_prepare: failed to unpack message");
      DRETURN(-1);
   }

   // CS-2206: refresh cert.pem with the reconnecting client's certificate
   // BEFORE publishing reconnect.info, so the shepherd's poll loop only ever
   // opens the reconnect connection once the matching cert is in place.
   int ret = execd_write_reconnect_cert(job_id, ja_task_id, nullptr, cred.get(),
                                        (uid_t)owner_uid, (gid_t)owner_gid);
   if (ret == 0) {
      // Stage 3 / CS-2144 will add a JWAITING_RECONNECT job state at qmaster level — at
      // execd we just write the file and let the shepherd's polling loop pick it up.
      ret = execd_write_reconnect_info(job_id, ja_task_id, nullptr,
                                       host.get(), (int)port, token.get(),
                                       (uid_t)owner_uid, (gid_t)owner_gid);
   }

   DRETURN(ret);
}
