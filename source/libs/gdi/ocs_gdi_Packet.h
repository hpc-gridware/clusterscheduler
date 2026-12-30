#pragma once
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
 * @brief The wire format a GDI request travels in
 */

#include <vector>

#include <arpa/inet.h>
#include <pthread.h>

#include <cinttypes>
#include "uti/sge_uidgid.h"
#include "uti/ocs_TaskQueue.h"

#include "comm/ocs_CommLimits.h"

#include "gdi/ocs_gdi_Task.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_MA.h"
#include "tom/ocs_List.h"
#include "tom/ocs_PackBuffer.h"

/// Queue the worker threads take GDI packets from
extern ocs::uti::TaskQueue &GlobalRequestQueue;
/// Queue the reader threads take read-only GDI packets from
extern ocs::uti::TaskQueue &ReaderRequestQueue;
/// Packets waiting for the reader data store to catch up before they may run
extern ocs::uti::TaskQueue &ReaderWaitingRequestQueue;

/// What kind of message a packet carries
typedef enum {
   PACKET_GDI_REQUEST,    ///< a GDI request, the usual case
   PACKET_REPORT_REQUEST, ///< a load or job report from an execution daemon
   PACKET_ACK_REQUEST     ///< an acknowledge, carrying no payload
} gdi_packet_request_type_t;

namespace ocs::gdi {
   /**
    * @brief Delete the packets still queued in the request queues at shutdown
    * @return nothing
    */
   void
   destroy_task_queues();

   // request types that can be encapsulated into packages/tasks

   /**
    * @brief One GDI message on the wire, holding a list of @ref Task
    *
    * A packet is what actually travels between a client and qmaster. It
    * carries the tasks, the sender's identity, and enough addressing for
    * qmaster to send the answer back to the right communication partner.
    *
    * Two paths exist. #execute_external packs the packet, sends it through the
    * commlib and waits for a reply. #execute_internal is used by qmaster's own
    * threads: nothing is packed or sent, the packet is simply put on
    * #GlobalRequestQueue and the caller waits on #cond until a worker signals
    * it through #broadcast_that_handled.
    */
   class Packet {
   public:
      pthread_mutex_t mutex; ///< guards #is_handled and #cond
      pthread_cond_t cond;   ///< signalled once the packet has been handled

   private:
      bool is_handled;       ///< true once a worker finished this packet

   public:
      /*
       * true if this structure was created by a qmaster
       * internal thread (scheduler, JVM...)
       */
      bool is_intern_request;                        ///< true when the packet was created by a qmaster internal thread, e.g. the scheduler

      // request_type GID/Report/ACK/...
      gdi_packet_request_type_t request_type;        ///< which kind of message this packet carries

      /*
       * set in qmaster to identify the source for this GDI packet.
       * qmaster will use that information to send a response
       * to the correct external communication partner using the
       * commlib infrastructure
       */
      char host[CL_MAXHOSTNAMELEN];                  ///< host the request came from, so the answer reaches it
      char ip[INET_ADDRSTRLEN];                      ///< address #host resolves to, empty for an internal request
      char commproc[CL_MAXHOSTNAMELEN];              ///< name of the sending component, e.g. `qconf`
      u_short commproc_id;                           ///< commlib id of the sending component
      uint32_t response_id;                          ///< id the answer must carry so the sender can match it
      uint64_t gdi_session;                          ///< session this request belongs to, for read-after-write consistency

      /*
       * GDI version of this structure
       */
      uint32_t version;                              ///< GDI version of the sender, checked on unpack

      /*
       * pointers to the first and last task part of a multi
       * GDI request. This list contains at least one element
       */
      std::vector<Task *> tasks;                     ///< the operations this packet carries; always at least one

      /*
       * User/group information of that user which used GDI functionality.
       * Used in qmasters GDI handling code to identify if that
       * user has the allowance to do the requested GDI activities.
       */
      uid_t uid;                                     ///< user id of the caller, used for the permission check in qmaster
      gid_t gid;                                     ///< primary group id of the caller
      char user[MAX_USER_GROUP];                     ///< user name of the caller, as long as the pack buffer holds it
      char group[MAX_USER_GROUP];                    ///< primary group name of the caller
      int amount;                                    ///< number of supplementary groups in #grp_array
      ocs_grp_elem_t *grp_array;                     ///< supplementary groups of the caller

      /*
       * Packbuffer used for GDI GET requests to directly store the
       * result of lSelectHashPack()
       *
       * EB: TODO: Cleanup: eleminate "pb" from ocs::gdi::Packet
       *
       *    We might eliminate this member as soon as pure GDI GET
       *    requests are handled by some kind of read only thread.
       *    in qmaster. Write requests don't need the packbuffer.
       *    Due to that fact we could create and release the packbuffer
       *    in the the listener thread and use lists (part
       *    of the task sublist) to transfer GDI result information
       *    from the worker to the listener then we are able to
       *    remove pb.
       */
      /**
       * @brief Buffer a GET request's result is packed into directly
       *
       * Lets `lSelectHashPack()` write straight into the outgoing buffer
       * instead of building an intermediate list; see
       * Task::do_select_pack_simultaneous.
       *
       * @todo eliminate "pb" from ocs::gdi::Packet. It could go once pure GDI
       *       GET requests are handled by a read-only thread in qmaster: write
       *       requests do not need it, so the listener thread could create and
       *       release the buffer and use lists to carry the result from
       *       the worker back to the listener.
       */
      sge_pack_buffer pb;

      // DS hint
      uint32_t ds_type;                              ///< which data store, and therefore which thread type, should execute this packet

      Packet();
      ~Packet();

      int append_task(Task *task);

      void create_multi_answer(ocs::tom::ListPtr<ocs::tom::MA> &malp);

      /// Has a worker finished this packet?
      bool get_is_handled();
      /// Block until a worker signals that this packet is finished
      void wait_till_handled();
      /// Mark this packet finished and wake everyone waiting on it
      void broadcast_that_handled();

      bool execute_internal(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      void wait_for_result_internal(ocs::tom::ListPtr<ocs::tom::MA> &malp);

      bool execute_external(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      void wait_for_result_external(ocs::tom::ListPtr<ocs::tom::MA> &malp);

      void take_auth_info(sge_pack_buffer *pb);

      uint32_t get_pb_size();
      bool unpack(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb);
      bool unpack_header(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb);

      bool pack(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb);
      bool pack_header(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb);
      bool pack_task(Task *task, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, sge_pack_buffer *pb, bool has_next);
      /// Log this packet's header and tasks at debug level
      void debug_print();
   };
}
