/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2025-2026 HPC-Gridware GmbH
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
 * @brief Packing, sending and receiving GDI packets
 */

#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_cond.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_Alloc.h"

#include "sgeobj/ocs_Version.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/tom/ocs_tom_MA.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_Raw.h"

#include "gdi/ocs_gdi_ClientBase.h"
#include "gdi/sge_gdi_data.h"
#include "gdi/ocs_gdi_Packet.h"
#include "gdi/ocs_gdi_Task.h"

#include "msg_gdilib.h"
#include "msg_qmaster.h"

#include <ocs_gdi_ClientServerBase.h>

#define CLIENT_WAIT_TIME_S 1 ///< how long a client waits for a packet to be handled before checking again
#define GDI_PACKET_MUTEX "gdi_packet_mutex" ///< name of Packet::mutex, used in the lock trace
// Never destroyed: a thread still blocked in a queue when the process exits must not meet a destroyed
// condition variable. ocs::gdi::destroy_task_queues() frees the packets still queued at shutdown.
ocs::uti::TaskQueue &GlobalRequestQueue = *new ocs::uti::TaskQueue;
ocs::uti::TaskQueue &ReaderRequestQueue = *new ocs::uti::TaskQueue;
ocs::uti::TaskQueue &ReaderWaitingRequestQueue = *new ocs::uti::TaskQueue;

/**
 * @brief Fetch a value from the commlib parameter list
 *
 * @param name name of the parameter
 * @return the value, or no value when the parameter is not set
 */
static std::optional<std::string> ocs_get_cl_parameter(const char *name) {
   if (std::string value; cl_com_get_parameter_list_value(name, &value) == CL_RETVAL_OK) {
      return value;
   }
   return std::nullopt;
}

/**
 * @brief Is the commlib parameter `cl_ping` set to true?
 *
 * @return true when `cl_ping=true` is configured
 */
static bool get_cl_ping_value() {
   bool do_ping = false;

   if (const auto cl_ping = ocs_get_cl_parameter("cl_ping"); cl_ping) {
      if (strcasecmp(cl_ping->c_str(), "true") == 0) {
         do_ping = true;
      }
   }
   return do_ping;
}

/**
 * @brief The number of GDI retries configured with the commlib parameter `gdi_retries`
 *
 * @return the number of retries, 0 when the parameter is not set or no number
 */
static int get_gdi_retries_value() {
   DENTER(GDI_LAYER);
   int retries = 0;
   if (const auto gdi_retries = ocs_get_cl_parameter("gdi_retries"); gdi_retries) {
      // strict (CS-3438): a value that is no number means no retries, as atoi() gave for "x"; "3x" was 3
      if (!ocs::uti::parse_number(*gdi_retries, retries)) {
         DPRINTF("gdi_retries \"%s\" is no number, no retries\n", gdi_retries->c_str());
         retries = 0;
      }
   }
   DRETURN(retries);
}

static bool
sge_gdi_map_pack_errors(int pack_ret, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(GDI_LAYER);

   switch (pack_ret) {
   case PACK_SUCCESS:
      break;
   case PACK_ENOMEM:
      DTRACE;
      answer_list_add_sprintf(answer_list, STATUS_ERROR2, ANSWER_QUALITY_ERROR,
                              MSG_GDI_MEMORY_NOTENOUGHMEMORYFORPACKINGGDIREQUEST);
      break;
   case PACK_FORMAT:
      DTRACE;
      answer_list_add_sprintf(answer_list, STATUS_ERROR3, ANSWER_QUALITY_ERROR,
                              MSG_GDI_REQUESTFORMATERROR);
      break;
   default:
      DTRACE;
      answer_list_add_sprintf(answer_list, STATUS_ERROR1, ANSWER_QUALITY_ERROR,
                              MSG_GDI_UNEXPECTEDERRORWHILEPACKINGGDIREQUEST);
      break;
   }
   DRETURN(pack_ret == PACK_SUCCESS);
}

/**
 * @brief Delete the GDI packet a task carries; the queue does not own it
 * @param task a task taken off a request queue
 * @return nothing
 */
static void
destroy_queued_packet(const ocs::uti::Task &task) {
   if (task.type == ocs::uti::TaskType::GDI_PACKET) {
      delete static_cast<ocs::gdi::Packet *>(task.data);
   }
}

/**
 * @brief Delete the packets still queued in the three request queues; called at shutdown after the worker and
 * reader threads have ended
 * @return nothing
 */
void
ocs::gdi::destroy_task_queues() {
   GlobalRequestQueue.clear(destroy_queued_packet);
   ReaderRequestQueue.clear(destroy_queued_packet);
   ReaderWaitingRequestQueue.clear(destroy_queued_packet);
}

/**
 * @brief An empty packet; its pack buffer holds no bytes until a request is read into it or packed
 */
ocs::gdi::Packet::Packet()
       : mutex(PTHREAD_MUTEX_INITIALIZER), cond(PTHREAD_COND_INITIALIZER), is_handled(false), is_intern_request(false),
         request_type(PACKET_GDI_REQUEST), host(""), ip(""), commproc(""), commproc_id(0),
         response_id(0), gdi_session(0), version(0), uid(0), gid(0), amount(0), grp_array(nullptr),
         ds_type(0) {
   DENTER(TOP_LAYER);
   version = ocs::Version::get_version();
   uti::condition_initialize(&cond);
   DRETURN_VOID;
}

/**
 * @brief Take the identity of the sender from the pack buffer of its request
 *
 * Copies user id, group id, user name and group name; the supplementary groups are moved, the pack buffer no
 * longer holds them.
 *
 * @param pb the pack buffer the request was read from, its authentication information already checked
 * @return nothing
 */
void ocs::gdi::Packet::take_auth_info(sge_pack_buffer *pb) {
   uid = pb->uid;
   gid = pb->gid;
   sge_strlcpy(user, pb->username, sizeof(user));
   sge_strlcpy(group, pb->groupname, sizeof(group));
   amount = pb->grp_amount;
   pb->grp_amount = 0;
   grp_array = pb->grp_array;
   pb->grp_array = nullptr;
}

/**
 * @brief Destroy the packet with its tasks, its mutex and condition, and the supplementary group array unless the
 *        packet only borrows it (internal request)
 */
ocs::gdi::Packet::~Packet() {
   DENTER(TOP_LAYER);

   for (auto *task : tasks) {
      delete task;
   }
   pthread_mutex_destroy(&mutex);
   pthread_cond_destroy(&cond);
   // in case of internal requests we borrow the supplementary groups from the component module
   // do not free them!
   if (!is_intern_request) {
      ocs::uti::c_free(grp_array);
   }
   DRETURN_VOID;
}

/**
 * @brief Add a task to this packet
 * @param task the task to append; the packet takes it over
 * @return the task's index, used to pick its answer out later
 */
int
ocs::gdi::Packet::append_task(gdi::Task *task) {
   DENTER(TOP_LAYER);
   tasks.push_back(task);
   DRETURN(tasks.size() - 1);
}

/**
 * @brief Build the multi answer list from the tasks' individual answers
 * @param[out] malp receives one entry per task; created with the first entry if it is empty
 */
void
ocs::gdi::Packet::create_multi_answer(ocs::tom::ListPtr<ocs::tom::MA> &malp) {
   DENTER(TOP_LAYER);

   /*
    * make multi answer list and move all data contained in packet
    * into that structure
    */
   for (size_t id = 0; id < tasks.size(); ++id) {
      Task *task = tasks[id];
      if (!malp) {
         // named and hashed as the free emplace_back() created a list with a 32 bit key
         malp = ocs::tom::ListPtr<ocs::tom::MA>::create("ulong_sublist");
      }
      const auto map = malp->emplace_back<MA_id>(static_cast<uint32_t>(id));

      if (get_response_from_master(task->command, task->sub_command)) {
         map.set<MA_objects>(task->data_list);
         task->data_list = nullptr;
      }

      map.set<MA_answers>(std::move(task->answer_list));
   }
   DRETURN_VOID;
}


/**
 * @brief Wait til packet is handled
 *
 * This function blocks the calling thread till another one executes
 * #broadcast_that_handled. Multiple threads can use
 * this call to get response if the packet is accessed by someone
 * else anymore.
 *
 * This function is used to synchronize packet producers (listerner,
 * scheduler, jvm thread ...) with packet consumers (worker threads)
 * which all use a packet queue to synchronize the access to
 * packet elements.
 *
 * Packet producers store packets in the packet queue and then
 * they call this function to wait that they can access the packet
 * structure again.
 *
 * The wait is repeated every CLIENT_WAIT_TIME_S seconds until the packet is marked as handled.
 *
 * @note MT-NOTE: wait_till_handled() is MT safe
 *
 * @see `sge_gdi_packet_queue_wait_for_new_packet()`, `sge_gdi_packet_queue_store_notify()`, #broadcast_that_handled, #get_is_handled
 */
void
ocs::gdi::Packet::wait_till_handled() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex packet_lock(GDI_PACKET_MUTEX, &mutex);

   while (!is_handled) {
      DPRINTF("waiting for packet to be handling by worker\n");
      ocs::uti::cond_timedwait(&cond, packet_lock, CLIENT_WAIT_TIME_S);
   }

   packet_lock.unlock();

   DPRINTF("got signal that packet is handled\n");

   DRETURN_VOID;
}

/**
 * @brief Returns if packet was handled by worker
 *
 * Returns if the given packet was already handled by a worker thread.
 * "true" means that the packet is completely done so that a call
 * to ocs::gdi::Client::sge_gdi_packet_wait_till_handled() will return immediately. If
 * "false" is returned the packet is not finished so a call to
 * ocs::gdi::Client::sge_gdi_packet_wait_till_handled() might block when it is called
 * afterwards.
 *
 * @return true if the packet was already handled by a worker, false if it is not done yet
 *
 * @note MT-NOTE: ocs::gdi::Client::sge_gdi_packet_is_handled() is MT safe
 *
 * @see `sge_gdi_packet_queue_wait_for_new_packet()`, `sge_gdi_packet_queue_store_notify()`, #broadcast_that_handled
 */
bool
ocs::gdi::Packet::get_is_handled() {
   DENTER(TOP_LAYER);
   ocs::uti::ScopedMutex packet_lock(GDI_PACKET_MUTEX, &mutex);
   bool ret = is_handled;
   packet_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief Marks the packet as handled and wakes up all threads waiting for it
 *
 * Counterpart of #wait_till_handled, called by the worker thread that finished the packet.
 *
 * @note MT-NOTE: broadcast_that_handled() is MT safe
 */
void ocs::gdi::Packet::broadcast_that_handled() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex packet_lock(GDI_PACKET_MUTEX, &mutex);
   is_handled = true;
   DPRINTF("broadcast that packet is handled\n");
   pthread_cond_broadcast(&cond);
   packet_lock.unlock();

   DRETURN_VOID;
}

/**
 * @brief Report a request to qmaster that failed, in a way a user understands, unless it is to be sent again
 *
 * When qmaster does not answer at all, the user is told that it cannot be contacted, and the commlib error only
 * when it is an unusual one; when qmaster is alive, `alive_text` says what went wrong. The act_qmaster file is
 * read again, so that the next request goes to a qmaster that took over meanwhile.
 *
 * A qmaster that is still reading its spooled data refuses the connection for now (CS-3522). Invariant: a request
 * is resent only if the connection it was queued on was refused at CRM time, which proves the message was never
 * transmitted - qmaster decides at the connect response only, never refuses an endpoint it admitted, and the commlib
 * writes a message only once the connection is connected. The connection is identified by its serial, which the
 * send returned (`request_serial`); a refusal of any other connection, also one another thread sharing the commlib
 * handle got while it reconnected, is not taken for the request's. Hence:
 * - The request was queued (`not_sent` false): it is sent again only when exactly `request_serial` was refused.
 *   An unknown serial (0), a serial the handle no longer remembers and a handle that vanished or was re-created
 *   meanwhile all read as not refused: the request is not sent again. When qmaster refuses the alive check, it
 *   is starting up again and the request may have reached its predecessor; that is reported, not retried.
 * - The request was not queued (`not_sent` true): nothing was transmitted whatever happened, so it is sent again
 *   when the connection the send found was refused, or when qmaster refuses the alive check for now.
 *
 * @param[out] answer_list receives the error
 * @param alive_text what failed, for the case that qmaster is alive
 * @param request_serial serial of the commlib connection the request was queued on, or the send found, 0 when
 *                       unknown; see ocs::gdi::ClientBase::connection_refused_not_ready()
 * @param not_sent true when the commlib did not take the request, so that it was certainly not transmitted; false
 *                 when it was queued, also when the send failed afterwards or the receive of the answer failed
 * @param[out] not_ready_reason receives the reason qmaster gave when it refused the connection for now
 * @return true when the request did not reach qmaster because it refused the connection for now and nothing was
 *         reported: the caller sends it again; false when the failure was reported
 */
static bool
ocs_gdi_report_qmaster_failure(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *alive_text,
                               const uint64_t request_serial, const bool not_sent, std::string &not_ready_reason) {
   DENTER(TOP_LAYER);
   // exactly the connection of the request was refused; asked before the alive check, which opens its own
   if (ocs::gdi::ClientBase::connection_refused_not_ready(request_serial, &not_ready_reason)) {
      DRETURN(true);
   }
   const int commlib_error = ocs::gdi::ClientBase::gdi_is_alive(answer_list, &not_ready_reason);
   if (commlib_error == CL_RETVAL_SERVICE_NOT_READY) {
      if (not_sent) {
         // nothing was queued, nothing can have been transmitted
         DRETURN(true);
      }
      // qmaster is starting up again; whether the request reached its predecessor is unknown, it is not resent
      const char *mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(false);
      answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                              MSG_GDI_QMASTER_RESTARTING_SUSS, to_cstr(QMASTER), bootstrap_get_sge_qmaster_port(),
                              mastername != nullptr ? mastername : "<nullptr>",
                              not_ready_reason.empty() ? ocs::comm::error_text(CL_RETVAL_SERVICE_NOT_READY)
                                                       : not_ready_reason.c_str());
      DRETURN(false);
   }
   if (commlib_error != CL_RETVAL_OK) {
      const uint32_t sge_qmaster_port = bootstrap_get_sge_qmaster_port();
      // Here we update the qmaster name in ClientBase.
      // When we next try to connect to sge_qmaster we will connect to the right host.
      const char *mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(true);

      if (commlib_error == CL_RETVAL_CONNECT_ERROR || commlib_error == CL_RETVAL_CONNECTION_NOT_FOUND) {
         /* For the default case, just print a simple message */
         answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                 MSG_GDI_UNABLE_TO_CONNECT_SUS, to_cstr(QMASTER), sge_qmaster_port,
                                 mastername != nullptr ? mastername : "<nullptr>");
      } else {
         /* For unusual errors, give more detail */
         answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                 MSG_GDI_CANT_SEND_MSG_TO_PORT_ON_HOST_SUSS, to_cstr(QMASTER), sge_qmaster_port,
                                 mastername != nullptr ? mastername : "<nullptr>",
                                 ocs::comm::error_text(commlib_error));
      }
   } else {
      answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR, SFNMAX, alive_text);
   }
   DRETURN(false);
}

/**
 * @brief Pause before a request that qmaster refused for now is sent again (CS-3522)
 *
 * The pause starts with 1 s and doubles up to 4 s. No pause is made, and false is returned, when the time since
 * the first attempt plus the pause would exceed the synchronous receive timeout of the client's commlib handle:
 * a request refused for now is not delayed longer than an answer is waited for.
 *
 * During the pause the commlib is triggered, so that it finishes closing the refused connection also in a client
 * without commlib threads; otherwise the next attempt would find the connection still closing.
 *
 * @param first_attempt when the request was sent the first time, see sge_get_gmt64()
 * @param[in,out] pause seconds to pause now, set to the pause before the next attempt
 * @param[out] waited seconds since the first attempt
 * @return true after the pause, false when the request is to be given up
 */
static bool
ocs_gdi_pause_before_retry(const uint64_t first_attempt, int &pause, uint32_t &waited) {
   DENTER(TOP_LAYER);
   const uint64_t now = sge_get_gmt64();
   waited = now > first_attempt ? static_cast<uint32_t>(sge_gmt64_to_gmt32(now - first_attempt)) : 0;

   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
   if (handle == nullptr || waited + pause > static_cast<uint32_t>(std::max(handle->synchron_receive_timeout, 0))) {
      DRETURN(false);
   }
   const uint64_t pause_end = now + sge_gmt32_to_gmt64(pause);
   while (sge_get_gmt64() < pause_end) {
      cl_commlib_trigger(handle, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
   }
   pause = std::min(pause * 2, 4);
   DRETURN(true);
}

/**
 * @brief Wait for the answer to a GDI request as long as `gdi_timeout` says (CS-3614)
 *
 * A client learns `gdi_timeout` from the connect response of qmaster. The commlib opens the connection only
 * after the request was queued, so the value may still be unknown when the wait for the first answer starts.
 * The wait then runs in slices of a second, and the deadline is moved as soon as the value is known. Before,
 * the whole first wait used the timeout preset in the handle, and a different `gdi_timeout` took effect only
 * from the first retry on, which needed `gdi_retries`.
 *
 * After the wait the synchronous receive timeout of the handle is the full timeout that applied, which is
 * what later uses of the handle expect. A `gdi_timeout` that is no positive number keeps the preset timeout.
 *
 * @note The handle is shared by the threads of a client, as before. A thread that starts a wait while another
 *       one waits in slices takes the slice as its preset, until `gdi_timeout` is known.
 *
 * @param handle the commlib handle of the client, may be nullptr
 * @param rcv_host host to accept the answer from, then the actual one, see sge_gdi_get_any_request()
 * @param rcv_commproc component to accept the answer from, then the actual one
 * @param id commlib id to accept the answer from, then the actual one
 * @param rpb receives the answer
 * @param tag tag to accept, then the actual one
 * @param message_id id of the request whose answer is awaited
 * @return the result of the last sge_gdi_get_any_request(), CL_RETVAL_SYNC_RECEIVE_TIMEOUT when the timeout
 *         expired
 */
static int
ocs_gdi_receive_answer(cl_com_handle_t *handle, char *rcv_host, char *rcv_commproc, u_short *id, sge_pack_buffer *rpb,
                       ocs::gdi::ClientServerBase::ClientServerBaseTag *tag, const uint32_t message_id) {
   DENTER(GDI_LAYER);
   // the timeout preset in the handle applies until qmaster told its gdi_timeout
   const int preset_timeout = handle != nullptr ? handle->synchron_receive_timeout : 0;
   const auto start = std::chrono::steady_clock::now();
   while (true) {
      std::optional<int> gdi_timeout;
      if (const auto gdi_timeout_str = ocs_get_cl_parameter("gdi_timeout"); gdi_timeout_str) {
         // strict (CS-3438): a value that is no number keeps the timeout, atoi() set it to 0;
         // the commlib refuses a timeout that is not positive
         if (int value = 0; ocs::uti::parse_number(*gdi_timeout_str, value) && value > 0) {
            gdi_timeout = value;
         } else {
            DPRINTF("gdi_timeout \"%s\" is no positive number, the timeout is kept\n", gdi_timeout_str->c_str());
         }
      }
      const int timeout = gdi_timeout.value_or(preset_timeout);
      const auto waited = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start);
      const int remaining = std::max(timeout - static_cast<int>(waited.count()), 0);
      if (handle != nullptr && remaining == 0) {
         // gdi_timeout arrived after it had already expired
         cl_com_set_synchron_receive_timeout(handle, timeout);
         DRETURN(CL_RETVAL_SYNC_RECEIVE_TIMEOUT);
      }

      // a known timeout is waited for in one go, an unknown one in slices, so that it applies once it arrives
      const bool last_wait = handle == nullptr || gdi_timeout.has_value() || remaining <= 1;
      if (handle != nullptr) {
         cl_com_set_synchron_receive_timeout(handle, last_wait ? remaining : 1);
      }
      const int gdi_error = ocs::gdi::ClientServerBase::sge_gdi_get_any_request(rcv_host, rcv_commproc, id, rpb, tag,
                                                                               true, message_id, nullptr);
      if (last_wait || gdi_error != CL_RETVAL_SYNC_RECEIVE_TIMEOUT) {
         if (handle != nullptr) {
            cl_com_set_synchron_receive_timeout(handle, timeout);
         }
         DRETURN(gdi_error);
      }
   }
}

/**
 * @brief Pack this packet, send it to qmaster through the commlib and receive the answer
 *
 * The path an ordinary client takes. A job submission is verified by the client JSV first.
 *
 * A qmaster that is still reading its spooled data refuses new connections with "service not ready" (CS-3522).
 * The request is then packed and sent again in a loop: every attempt packs the packet anew, sends it and waits for
 * the answer; after a failure ocs_gdi_report_qmaster_failure() decides whether the attempt is repeated, and
 * ocs_gdi_pause_before_retry() pauses 1 s, 2 s, then 4 s between attempts until the synchronous receive timeout of
 * the client's commlib handle, counted from the first attempt, would be exceeded. Then one error says that qmaster
 * was not ready in time. Every other failure ends the loop with the error reported.
 *
 * Invariant: a request is resent only if it cannot have reached qmaster, i.e.
 * - the commlib never took it (the send failed before it was queued), or
 * - the connection it was queued on, identified by the serial the send returned, was refused at CRM time.
 *   qmaster decides at the connect response only and never refuses an endpoint it admitted, and the commlib
 *   writes a message only once its connection is connected, so a refused connection transmitted nothing.
 * A refusal of any other connection, also one of another thread sharing the commlib handle, and a refused alive
 * check after a queued request (qmaster may be starting up again after it got the request) never lead to a resend.
 *
 * @param[out] answer_list receives packing, JSV or communication errors
 * @return true when the answer of qmaster was received and matches the request
 */
bool ocs::gdi::Packet::execute_external(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   bool ret = true;
   sge_pack_buffer rpb;
   int commlib_error;
   uint32_t message_id = 0;


    /*
     * Now we will execute the JSV script if we got a job submission request.
     * It is necessary to dechain the job which is verified because the
     * job verification process might destroy the job and create a completely
     * new one with adjusted job attributes.
     */
    Task *task = tasks[0];

    if (task->target == Target::JB_LIST && (task->command == Command::ADD || task->command == Command::COPY)) {
       // the data of a job submission are the jobs (JB) the client built
       const auto jobs = ocs::tom::List<ocs::tom::JB>::from_typed(task->data_list);
       auto next_job = jobs.back();
       while (ret && next_job) {
          const auto job = next_job;
          next_job = job.next();

          auto verified = jobs.extract(job);
          ret &= jsv_do_verify(JSV_CONTEXT_CLIENT, verified, answer_list, false);
          // lInsertElem() refused a null element, as the verification may leave one
          if (verified) {
             jobs.push_front(std::move(verified));
          }
       }
    }

   /*
    * Pack, send and wait for the answer. A qmaster that is still reading its spooled data refuses the connection
    * for now (CS-3522). Such a request did not reach it, so it is packed and sent again after a short pause until
    * the synchronous receive timeout of the client is used up; a short startup only delays the request.
    */
   const uint64_t first_attempt = sge_get_gmt64();
   int retry_pause = 1;
   while (ret) {
      sge_pack_buffer pb;
      bool pb_initialized = false;
      bool not_ready = false;
      std::string not_ready_reason;
      // the connection this attempt is queued on, see ocs_gdi_report_qmaster_failure()
      uint64_t request_serial = 0;
      // whether the commlib took this attempt; only one it did not take is certainly not transmitted
      bool request_queued = false;

      /*
       * pack packet into packbuffer
       */
      if (size_t size = get_pb_size(); size > 0) {
         int pack_ret = ocs::tom::try_init_buffer(&pb, size);
         if (pack_ret != PACK_SUCCESS) {
            answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                    "unable to prepare packbuffer for sending request");
            ret = false;
         } else {
            pb_initialized = true;
         }
      }
      if (ret) {
         ret = pack(answer_list, &pb);
      }

      /*
       * send packbuffer to master. keep care that user does not see
       * commlib related error messages if master is not up and running
       */
      if (ret) {
         const char *tmp_commproc = to_cstr(QMASTER);
         const char *tmp_host = ClientBase::gdi_get_act_master_host(false);
         int tmp_id = 1;
         int tmp_response_id = 0;
         commlib_error = ClientServerBase::sge_gdi_send_any_request(0, &message_id, tmp_host, tmp_commproc, tmp_id, &pb,
                                                                ClientServerBase::TAG_GDI_REQUEST, tmp_response_id,
                                                                nullptr, &request_serial, &request_queued);
         if (commlib_error != CL_RETVAL_OK) {
            not_ready = ocs_gdi_report_qmaster_failure(answer_list, MSG_GDI_SENDINGGDIREQUESTFAILED,
                                                       request_serial, !request_queued, not_ready_reason);
            ret = false;
         }
      }

      /* after this point we do no longer need pb - free its resources */
      if (pb_initialized) {
         ocs::tom::clear_buffer(&pb);
      }

      /*
       * wait for response from master; also here keep care that commlib
       * related error messages are hidden if master is not up and running anymore
       */
      if (ret) {
         const char *commproc = to_cstr(QMASTER);
         const char *host = ClientBase::gdi_get_act_master_host(false);
         char rcv_host[CL_MAXHOSTNAMELEN+1];
         char rcv_commproc[CL_MAXHOSTNAMELEN+1];
         ClientServerBase::ClientServerBaseTag tag = ClientServerBase::TAG_GDI_REQUEST;
         u_short id = 1;
         int gdi_error = CL_RETVAL_OK;
         int runs = 0;
         int retries;

         sge_strlcpy(rcv_host, host, sizeof(rcv_host));
         sge_strlcpy(rcv_commproc, commproc, sizeof(rcv_commproc));

         // running this loop as long as configured in gdi_retries, doing a break after getting a gdi_request
         do {
            // waits as long as gdi_timeout says, also when qmaster tells it only during the wait (CS-3614)
            gdi_error = ocs_gdi_receive_answer(cl_com_get_handle(component_get_component_name(), 0), rcv_host,
                                               rcv_commproc, &id, &rpb, &tag, message_id);

            bool do_ping = get_cl_ping_value();
            retries = get_gdi_retries_value();

            if (gdi_error == CL_RETVAL_OK) {
               // CS-3710: in Munge mode require the answer to carry the qmaster's own sender identity.
               // This rejects a message that does not originate from the current master host being
               // mistaken for the qmaster's answer.
               if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE) &&
                   !ClientServerBase::auth_info_sender_is(&rpb, commproc, host)) {
                  answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                          MSG_GDI_RECEIVEDANSWERFROMNONMASTER_SSS, rpb.sender_name,
                                          rpb.sender_host, host != nullptr ? host : "");
                  ocs::tom::clear_buffer(&rpb);
                  ret = false;
                  break;
               }
               /*no error happened, leaving while*/
               ret = true;
               break;
            } else {
               ret = false;
               // this error appears if qmaster or any qmaster thread is not responding or overloaded
               if (gdi_error == CL_RETVAL_SYNC_RECEIVE_TIMEOUT) {
                  std::unique_ptr<ocs::comm::StatusInfo> cl_endpoint_status;
                  DPRINTF("TEST_2372_OUTPUT: CL_RETVAL_SYNC_RECEIVE_TIMEOUT: RUNS=" sge_u32 "\n", runs);

                  cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
                  if (handle != nullptr) {
                     DPRINTF("TEST_2372_OUTPUT: GDI_TIMEOUT=%d\n", handle->synchron_receive_timeout);
                  }
                  if (do_ping) {
                     DPRINTF("TEST_2372_OUTPUT: CL_PING=TRUE\n");
                     cl_commlib_get_endpoint_status(handle, rcv_host, rcv_commproc, id, cl_endpoint_status);
                     if (cl_endpoint_status != nullptr) {
                        if (cl_endpoint_status->application_status != 0) {
                           DPRINTF("TEST_2372_OUTPUT: QPING: error\n");
                        } else {
                           DPRINTF("TEST_2372_OUTPUT: QPING: ok\n");
                        }
                        cl_endpoint_status.reset();
                     } else {
                        DPRINTF("TEST_2372_OUTPUT: QPING: failed\n");
                        break;
                     }
                  } else {
                     DPRINTF("TEST_2372_OUTPUT: CL_PING=FALSE\n");
                  }
               } else {
                  break;
               }
            }
            /* only increment runs if retries != -1 (-1 means retry forever) */
         } while (retries == -1 || runs++ < retries);

         if (!ret) {
            /* The request was handed to the commlib. It is sent again only when the connection it was queued on
             * was refused for now, which proves it did not reach qmaster; a refused alive check proves nothing
             * here, the request may have been delivered to a qmaster that died and is starting up again
             * (CS-3522). */
            std::string receive_failed;
            ocs::uti::sprintf_assign(receive_failed, MSG_GDI_RECEIVEGDIREQUESTFAILED_US, message_id,
                                     ocs::comm::error_text(gdi_error));
            not_ready = ocs_gdi_report_qmaster_failure(answer_list, receive_failed.c_str(), request_serial, false,
                                                       not_ready_reason);
         }
      }

      if (!not_ready) {
         break;
      }
      uint32_t waited = 0;
      if (!ocs_gdi_pause_before_retry(first_attempt, retry_pause, waited)) {
         // one line that says why, instead of the commlib error and a failing alive check (CS-3522)
         const char *mastername = ClientBase::gdi_get_act_master_host(false);
         answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                 MSG_GDI_QMASTER_NOT_READY_SUSUS, to_cstr(QMASTER), bootstrap_get_sge_qmaster_port(),
                                 mastername != nullptr ? mastername : "<nullptr>", waited,
                                 not_ready_reason.empty() ? ocs::comm::error_text(CL_RETVAL_SERVICE_NOT_READY)
                                                          : not_ready_reason.c_str());
         break;
      }
      DPRINTF("qmaster is not ready yet, sending the request again\n");
      ret = true;
   }

   /*
    * unpack result. the returned packet contains data and/or answer lists
    */
   Packet *ret_packet = nullptr;
   if (ret) {
      ret_packet = new Packet();
      ret = ret_packet->unpack(answer_list, &rpb);
      if (!ret) {
         DTRACE;
         delete ret_packet;
      }
      ocs::tom::clear_buffer(&rpb);
   }

   /*
    * consistency check of received data:
    *    - is the packet id the same
    *    - does it contain the same number of tasks
    *    - is the task sequence and the task id of each received task the same
    */
   if (ret) {
      DTRACE;
      bool gdi_mismatch = false;

      if (!gdi_mismatch && tasks.size() != ret_packet->tasks.size()) {
         gdi_mismatch = true;
      }

      if (!gdi_mismatch) {
         for (size_t i = 0; i < tasks.size(); i++) {
            Task *send = tasks[i];
            Task *recv = ret_packet->tasks[i];

            send->reset_data_list(recv->take_data_list());
            send->answer_list = std::move(recv->answer_list);
         }
      }
      if (gdi_mismatch) {
         /* For unusual errors, give more detail */
         answer_list_add_sprintf(answer_list, STATUS_NOQMASTER, ANSWER_QUALITY_ERROR,
                                 SFNMAX, MSG_GDI_MISMATCH_SEND_RECEIVE);
         ret = false;
      }
   }


   delete ret_packet;
   DRETURN(ret);
}

/**
 * @brief Hand this packet to a worker thread inside qmaster
 *
 * Fills in the caller's identity from the component, then puts the
 * packet on #GlobalRequestQueue. Nothing is packed or sent — this is the
 * path qmaster's own threads take.
 *
 * @param[out] answer_list receives errors detected while queueing
 * @return true when the packet was queued
 */
bool
ocs::gdi::Packet::execute_internal(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   // fill in packet data for internal request - we don't get it via a pack buffer
   strncpy(commproc, to_cstr(QMASTER), sizeof(commproc)-1);
   strncpy(host, ClientBase::gdi_get_act_master_host(false), sizeof(host)-1);
   // @todo make a function for filling in all the user data in a single call
   uid = component_get_uid();
   gid = component_get_gid();
   sge_strlcpy(user, component_get_username(), sizeof(user));
   sge_strlcpy(group, component_get_groupname(), sizeof(group));
   component_get_supplementray_groups(&amount, &grp_array);
   is_intern_request = true;

   bool ret = true;

   /*
    * append the packet to the packet list of the worker threads
    */
   GlobalRequestQueue.store_notify(ocs::uti::TaskType::GDI_PACKET, this);
   DRETURN(ret);
}

/**
 * @brief Wait for the reply to a packet sent by #execute_external
 * @param[out] malp receives the multi answer list
 */
void
ocs::gdi::Packet::wait_for_result_external(ocs::tom::ListPtr<ocs::tom::MA> &malp) {
   DENTER(TOP_LAYER);

   /*
    * The packet itself has already be executed in ocs::gdi::Client::sge_gdi_packet_execute_external()
    * so it is only necessary to create the multi answer and do cleanup
    */
   create_multi_answer(malp);

   DRETURN_VOID;
}

/**
 * @brief Wait for a packet queued by #execute_internal and take its answers
 * @param[out] malp receives the multi answer list
 */
void
ocs::gdi::Packet::wait_for_result_internal(ocs::tom::ListPtr<ocs::tom::MA> &malp) {
   DENTER(TOP_LAYER);
   wait_till_handled();
   create_multi_answer(malp);
   DRETURN_VOID;
}

/**
 * @brief How large a packbuffer this packet needs
 * @return the size in bytes, measured by packing in counting mode
 */
uint32_t
ocs::gdi::Packet::get_pb_size() {
   DENTER(TOP_LAYER);
   uint32_t ret = 0;
   bool local_ret;
   ocs::tom::ListPtr<ocs::tom::AN> local_answer_list;
   sge_pack_buffer tmppb;

   ocs::tom::try_init_buffer(&tmppb, 0, true, false);
   local_ret = pack(&local_answer_list, &tmppb);
   if (local_ret) {
      ret = static_cast<uint32_t>(ocs::tom::buffer_used(&tmppb));
   }
   ocs::tom::clear_buffer(&tmppb);
   DRETURN(ret);
}

/**
 * @brief Read a whole packet, header and tasks, out of a packbuffer
 * @param[out] answer_list receives the reason on failure
 * @param pb the buffer to read from
 * @return true on success
 */
bool
ocs::gdi::Packet::unpack(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb) {
   DENTER(TOP_LAYER);
   bool ret = true;
   bool has_next;
   int pack_ret;


   unpack_header(answer_list, pb);

   do {
      // owned here until it is complete, so that a task read in part is freed with what it holds
      auto task = std::make_unique<gdi::Task>();
      uint32_t target_ulong32 = 0;
      uint32_t command = 0;
      uint32_t sub_command = 0;
      uint32_t has_next_int = 0;

      if ((pack_ret = ocs::tom::try_get_uint32(pb, &command))) {
         goto error_with_mapping;
      }
      task->command = static_cast<Command>(command);

      if ((pack_ret = ocs::tom::try_get_uint32(pb, &sub_command))) {
         goto error_with_mapping;
      }
      task->sub_command = static_cast<SubCommand>(sub_command);

      if ((pack_ret = ocs::tom::try_get_uint32(pb, &target_ulong32))) {
         goto error_with_mapping;
      }
      task->target = static_cast<Target>(target_ulong32);

      // data list, answer list, condition and selection, in this order; a format error or no memory is mapped
      // to an answer as the return code of tom_unpack_list(), tom_unpack_cond() and tom_unpack_enum() was
      try {
         // the data list is of any type: the listener checks it against the target (CS-3125)
         task->reset_data_list(ocs::tom::unpack_raw_list(pb));
         // an answer list as it was packed; taken over unchecked like the data list, a daemon thread must not
         // throw
         task->answer_list = ocs::tom::ListPtr<ocs::tom::AN>::from_typed(ocs::tom::unpack_raw_list(pb).release());
         task->condition.reset(ocs::tom::unpack_where(pb));
         task->enumeration.reset(ocs::tom::unpack_what(pb));
      } catch (const ocs::tom::PackException &e) {
         pack_ret = e.code();
         goto error_with_mapping;
      }

      if ((pack_ret = ocs::tom::try_get_uint32(pb, &has_next_int))) {
         goto error_with_mapping;
      }
      has_next = (has_next_int > 0);

      append_task(task.release());
   } while (has_next);

   DRETURN(ret);
error_with_mapping:
   ret = sge_gdi_map_pack_errors(pack_ret, answer_list);
   DRETURN(ret);
}

/**
 * @brief Read only the header, so the receiver can decide who handles it
 * @param[out] answer_list receives the reason on failure
 * @param pb the buffer to read from
 * @return true on success
 */
bool
ocs::gdi::Packet::unpack_header(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb) {
   DENTER(TOP_LAYER);
   bool ret;
   int pack_ret;
   uint32_t tmp_version = 0;

   if ((pack_ret = ocs::tom::try_get_uint32(pb, &tmp_version))) {
      goto error_with_mapping;
   }
   version = tmp_version;
   /* JG: TODO (322): At this point we should check the version!
    **                 The existent check function ocs::gdi::Client::sge_gdi_packet_verify_version
    **                 cannot be called as necessary data structures are
    **                 available here (e.g. answer list).
    **                 Better do these changes at a more general place
    **                 together with (hopefully coming) further communication
    **                 redesign.
    */
error_with_mapping:
   ret = sge_gdi_map_pack_errors(pack_ret, answer_list);
   DRETURN(ret);
}

/**
 * @brief Write a whole packet, header and tasks, into a packbuffer
 * @param[out] answer_list receives the reason on failure
 * @param pb the buffer to append to
 * @return true on success
 */
bool
ocs::gdi::Packet::pack(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb) {
   DENTER(TOP_LAYER);
   bool ret = true;

   ret = pack_header(answer_list, pb);
   if (!ret) {
      DRETURN(ret);
   }

   for (size_t i = 0; i < tasks.size(); ++i) {
      bool has_next = (i < tasks.size() - 1);

      if (const bool ret = pack_task(tasks[i], answer_list, pb, has_next); !ret) {
         return ret;
      }
   }
   DRETURN(true);
}

/**
 * @brief Write only the header into a packbuffer
 * @param[out] answer_list receives the reason on failure
 * @param pb the buffer to append to
 * @return true on success
 */
bool
ocs::gdi::Packet::pack_header(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb) {
   DENTER(TOP_LAYER);
   bool ret = true;
   int pack_ret;

   pack_ret = ocs::tom::try_put_uint32(pb, version);
   if (pack_ret != PACK_SUCCESS) {
      goto error_with_mapping;
   }

   DRETURN(true);
error_with_mapping:
   ret = sge_gdi_map_pack_errors(pack_ret, answer_list);
   DRETURN(ret);
}

/**
 * @brief Write one task into a packbuffer
 * @param task the task to write
 * @param[out] answer_list receives the reason on failure
 * @param pb the buffer to append to
 * @param has_next true when another task follows, so the reader keeps going
 * @return true on success
 */
bool
ocs::gdi::Packet::pack_task(Task *task, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb,
                            bool has_next) {
   DENTER(TOP_LAYER);
   bool ret = true;
   int pack_ret;

   if (task != nullptr && !is_intern_request) {
      pack_ret = ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->command));
      if (pack_ret != PACK_SUCCESS) {
         goto error_with_mapping;
      }

      pack_ret = ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->sub_command));
      if (pack_ret != PACK_SUCCESS) {
         goto error_with_mapping;
      }

      pack_ret = ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->target));
      if (pack_ret != PACK_SUCCESS) {
         goto error_with_mapping;
      }

      /*
       * if the lSelect call was postponed then it will be done here.
       * here we are able to pack the result list directly into the packbuffer.
       * additionally it is necessary to add an answer to the answer list.
       * (which will be packed below).
       */
      if (task->do_select_pack_simultaneous) {
         // straight into the pack buffer with the bytes and the silent errors of lSelectHashPack(); data_list
         // points to the master list here and is not owned
         ocs::tom::select_pack(pb, "", task->data_list, task->condition.get(), task->enumeration.get());
         task->enumeration.reset();
         task->condition.reset();
         task->data_list = nullptr;

         /* DIRTY HACK: The "ok" message should be removed from the answer list
          * 05/21/2007 quality was ANSWER_QUALITY_INFO but this results in "ok"
          * messages on qconf side */
         answer_list_add(&(task->answer_list), MSG_GDI_OKNL, STATUS_OK, ANSWER_QUALITY_END);
      }

      // the data list unless it was selected above, then the answer list, the condition and the selection, the
      // bytes of tom_pack_list(), tom_pack_cond() and tom_pack_enum(); an error is mapped as their return code
      try {
         if (!task->do_select_pack_simultaneous) {
            ocs::tom::pack_list(pb, task->data_list, nullptr, 0);
         }
         ocs::tom::pack_list(pb, task->answer_list.get().raw(), nullptr, 0);
         ocs::tom::pack_where(pb, task->condition.get());
         ocs::tom::pack_what(pb, task->enumeration.get());
      } catch (const ocs::tom::PackException &e) {
         pack_ret = e.code();
         goto error_with_mapping;
      }

      pack_ret = ocs::tom::try_put_uint32(pb, has_next ? 1 : 0);
      if (pack_ret != PACK_SUCCESS) {
         goto error_with_mapping;
      }
   }

   DRETURN(ret);
 error_with_mapping:
   ret = sge_gdi_map_pack_errors(pack_ret, answer_list);
   if (task->do_select_pack_simultaneous) {
      // data_list references a master list
      // avoid it being freed when the packet/task gets freed
      task->data_list = nullptr;
   }
   DRETURN(ret);
}

void ocs::gdi::Packet::debug_print() {
   DENTER(TOP_LAYER);

   DPRINTF("packet->host = " SFQ "\n", host);
   DPRINTF("packet->commproc = " SFQ "\n", commproc);
   DPRINTF("packet->version = " sge_u32 "\n", version);
   DPRINTF("packet->tasks = %zu\n", tasks.size());

   for (auto *task : tasks) {
      task->debug_print();
   }
   DRETURN_VOID;
}

