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
 * @brief Module test of the send and received queues of a commlib handle (CS-3262)
 *
 * Since step 8l of the commlib redesign the application message queues are ocs::comm::SendMessageQueue and
 * ocs::comm::ReceivedMessageQueue on a std::deque:
 *   - AMQ-01 the send queue is first in, first out, an entry owns its destination and payload, and a popped
 *     entry hands them on;
 *   - AMQ-02 the received queue removes the oldest entry of a connection only, its snapshot stays valid while
 *     entries are removed;
 *   - AMQ-03 pushes from several threads under lock() all arrive.
 */

#include <thread>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/ocs_AppMessageQueue.h"
#include "comm/ocs_Connection.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Connections that are only stored, never used */
   ocs::comm::Connection connections[3];

   /**
    * @brief A destination endpoint
    * @param id the component id
    * @return the endpoint, freed by the entry that takes it
    */
   cl_com_endpoint_t *
   endpoint(const unsigned long id) {
      struct in_addr addr{};
      return cl_com_create_endpoint("host", "comp", id, &addr);
   }

   /**
    * @brief AMQ-01: the send queue
    * @return nothing
    */
   void
   test_send_queue() {
      ocs::comm::SendMessageQueue queue;
      {
         const ocs::comm::SendMessageQueue::Lock lock = queue.lock();
         CHECK(1, "a new send queue is empty", queue.empty(lock));
         for (unsigned long i = 1; i <= 3; i++) {
            const unsigned char byte = static_cast<unsigned char>(i);
            queue.push(lock, ocs::comm::SendQueueEntry(endpoint(i), CL_MIH_MAT_NAK,
                                                       ocs::ByteBuffer::copy_of(&byte, 1), 10 + i, 20 + i));
         }
         std::vector<unsigned long> order;
         bool fields_ok = true;
         while (!queue.empty(lock)) {
            ocs::comm::SendQueueEntry entry = queue.pop(lock);
            order.push_back(entry.destination != nullptr ? entry.destination->comp_id : 0);
            fields_ok = fields_ok && entry.ack_type == CL_MIH_MAT_NAK && entry.payload.size() == 1 &&
                        static_cast<unsigned char>(entry.payload.data()[0]) == entry.destination->comp_id &&
                        entry.response_mid == 10 + entry.destination->comp_id &&
                        entry.tag == 20 + entry.destination->comp_id;
         }
         CHECK(2, "the messages come out in the order they went in",
               order.size() == 3 && order[0] == 1 && order[1] == 2 && order[2] == 3);
         CHECK(3, "each popped entry carries its destination, payload, ack type, response id and tag", fields_ok);
      }

      ocs::comm::SendQueueEntry moved_from(endpoint(7), CL_MIH_MAT_ACK, ocs::ByteBuffer::copy_of("ab", 2), 0, 0);
      ocs::comm::SendQueueEntry moved_to(std::move(moved_from));
      CHECK(4, "moving an entry hands on the destination and the payload, the source keeps none",
            moved_from.destination == nullptr && moved_from.payload.empty() && moved_to.destination != nullptr &&
            moved_to.destination->comp_id == 7 && moved_to.payload.size() == 2);

      // entries left in a queue are freed with it (checked for leaks under ASAN)
      ocs::comm::SendMessageQueue left;
      {
         const ocs::comm::SendMessageQueue::Lock lock = left.lock();
         left.push(lock, ocs::comm::SendQueueEntry(endpoint(8), CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of("x", 1),
                                                   0, 0));
         CHECK(5, "a queue with an entry is not empty", !left.empty(lock));
      }
   }

   /**
    * @brief AMQ-02: the received queue
    * @return nothing
    */
   void
   test_received_queue() {
      ocs::comm::ReceivedMessageQueue queue;
      const ocs::comm::ReceivedMessageQueue::Lock lock = queue.lock();
      CHECK(11, "a new received queue is empty", queue.size(lock) == 0 && queue.entries(lock).empty());
      queue.push(lock, &connections[0]);
      queue.push(lock, &connections[1]);
      queue.push(lock, &connections[0]);
      queue.push(lock, &connections[2]);
      CHECK(12, "one entry per ready message, in order",
            queue.size(lock) == 4 && queue.entries(lock)[0] == &connections[0] &&
            queue.entries(lock)[1] == &connections[1] && queue.entries(lock)[2] == &connections[0] &&
            queue.entries(lock)[3] == &connections[2]);

      const std::vector<ocs::comm::Connection *> snapshot = queue.snapshot(lock);
      int removed = 0;
      for (const ocs::comm::Connection *connection : snapshot) {
         if (connection == &connections[0] && queue.remove_first(lock, connection)) {
            removed++;
         }
      }
      CHECK(13, "walking a snapshot while removing reaches every entry of a connection",
            snapshot.size() == 4 && removed == 2 && queue.size(lock) == 2);
      CHECK(14, "remove_first() takes only the oldest entry of a connection and keeps the order of the others",
            queue.entries(lock)[0] == &connections[1] && queue.entries(lock)[1] == &connections[2]);
      CHECK(15, "a connection without an entry is not removed",
            !queue.remove_first(lock, &connections[0]) && queue.size(lock) == 2);

      queue.push(lock, &connections[1]);
      queue.remove_first(lock, &connections[1]);
      CHECK(16, "of two entries of a connection the oldest goes, the newer stays behind the others",
            queue.size(lock) == 2 && queue.entries(lock)[0] == &connections[2] &&
            queue.entries(lock)[1] == &connections[1]);

      // CS-3627: the entries of a closed connection name the carrier of its messages, at their places
      queue.push(lock, &connections[1]);
      const std::size_t changed = queue.replace(lock, &connections[1], &connections[0]);
      CHECK(17, "replace() changes every entry of a connection at its place and only those",
            changed == 2 && queue.size(lock) == 3 && queue.entries(lock)[0] == &connections[2] &&
            queue.entries(lock)[1] == &connections[0] && queue.entries(lock)[2] == &connections[0] &&
            queue.replace(lock, &connections[1], &connections[2]) == 0);
   }

   /**
    * @brief AMQ-03: pushes from several threads
    * @return nothing
    */
   void
   test_threads() {
      constexpr int threads = 4;
      constexpr int per_thread = 1000;
      ocs::comm::ReceivedMessageQueue queue;
      std::vector<std::thread> workers;
      workers.reserve(threads);
      for (int t = 0; t < threads; t++) {
         workers.emplace_back([&queue, t] {
            for (int i = 0; i < per_thread; i++) {
               const ocs::comm::ReceivedMessageQueue::Lock lock = queue.lock();
               queue.push(lock, &connections[t % 3]);
            }
         });
      }
      for (std::thread &worker : workers) {
         worker.join();
      }
      const ocs::comm::ReceivedMessageQueue::Lock lock = queue.lock();
      CHECK(21, "every push of every thread arrived", queue.size(lock) == threads * per_thread);
   }

} // namespace

/**
 * @brief Run the application message queue scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"AMQ-01", "send queue of a handle (CS-3262)",
       "ocs::comm::SendMessageQueue is first in, first out and its entries own destination and payload",
       {"push three messages, pop them all", "move an entry", "leave an entry in a queue"},
       "the order is kept, every field arrives, a moved entry is empty",
       {}, {1, 2, 3, 4, 5}, test_send_queue},
      {"AMQ-02", "received queue of a handle (CS-3262)",
       "ocs::comm::ReceivedMessageQueue removes the oldest entry of a connection, a snapshot survives removals",
       {"push four entries of three connections", "remove the entries of one connection along a snapshot",
        "replace the entries of one connection by another one"},
       "one entry per message in order; removal takes the oldest of the connection only; replace() keeps the places",
       {}, {11, 12, 13, 14, 15, 16, 17}, test_received_queue},
      {"AMQ-03", "concurrent use of the received queue (CS-3262)",
       "pushes from several threads under lock() all arrive",
       {"push from four threads"},
       "the queue holds every push",
       {}, {21}, test_threads},
   });
}
