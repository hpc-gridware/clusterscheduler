#pragma once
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
 * @brief The queues between the application and the connections of a handle, on a std::deque (CS-3262)
 *
 * Lives beside the commlib rather than in lists/, because it works on #ocs::comm::Connection and
 * #cl_com_endpoint_t.
 */

#include <cstddef>
#include <deque>
#include <mutex>
#include <vector>

#include "uti/ocs_ByteBuffer.h"

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /** @brief A message handed over by cl_commlib_send_message() that is not on a connection yet */
   struct SendQueueEntry {
      cl_com_endpoint_t *destination{nullptr};          ///< Who the message goes to, owned by the entry
      cl_xml_ack_type_t ack_type{CL_MIH_MAT_UNDEFINED};  ///< Whether and when the peer acknowledges
      ocs::ByteBuffer payload;                           ///< The payload, owned by the entry
      unsigned long response_mid{0};                     ///< The message id this answers, or 0
      unsigned long tag{0};                              ///< The application's own tag

      SendQueueEntry() = default;

      /**
       * @brief An entry that takes over the destination and the payload
       * @param destination who the message goes to; freed with the entry
       * @param ack_type whether and when the peer acknowledges
       * @param payload the payload
       * @param response_mid the message id this answers, or 0
       * @param tag the application's own tag
       */
      SendQueueEntry(cl_com_endpoint_t *destination, cl_xml_ack_type_t ack_type, ocs::ByteBuffer &&payload,
                     unsigned long response_mid, unsigned long tag) noexcept;

      /** @brief Free the destination; the payload frees itself */
      ~SendQueueEntry();

      SendQueueEntry(const SendQueueEntry &) = delete;
      SendQueueEntry &operator=(const SendQueueEntry &) = delete;

      /**
       * @brief Take over another entry, which is left without destination and payload
       * @param other the entry to move from
       */
      SendQueueEntry(SendQueueEntry &&other) noexcept;

      SendQueueEntry &operator=(SendQueueEntry &&) = delete;
   };

   /**
    * @brief The send queue of a handle: messages cl_commlib_send_message() queued for the write thread
    *
    * Replaces the send half of the application message queue on top of the raw list; first in, first out. The
    * commlib drains the queue under its lock, so that two threads draining it cannot reorder the messages; the
    * lock is handed out with lock() and the members take the guard as a token. The mutex is not recursive.
    */
   class SendMessageQueue {
   public:
      /** @brief A guard of the queue mutex, the token the member functions require */
      using Lock = std::unique_lock<std::mutex>;

   private:
      mutable std::mutex mutex_;              ///< guards entries_
      std::deque<SendQueueEntry> entries_;    ///< the queued messages, oldest first

      /**
       * @brief Abort if a token does not hold the mutex of this queue
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

   public:
      SendMessageQueue() = default;
      SendMessageQueue(const SendMessageQueue &) = delete;
      SendMessageQueue &operator=(const SendMessageQueue &) = delete;

      /**
       * @brief Lock the queue
       * @return the guard; unlock() or its end releases the queue
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief Queue a message at the end
       * @param lock the token of lock()
       * @param entry the message
       * @return nothing
       * @throw std::bad_alloc if the queue cannot grow; @p entry keeps the message then
       */
      void push(const Lock &lock, SendQueueEntry &&entry);

      /**
       * @brief Take the oldest message off the queue
       * @param lock the token of lock(); the queue must not be empty
       * @return the message
       */
      [[nodiscard]] SendQueueEntry pop(const Lock &lock);

      /**
       * @brief Whether the queue is empty
       * @param lock the token of lock()
       * @return true if no message is queued
       */
      [[nodiscard]] bool empty(const Lock &lock) const;

      /**
       * @brief The number of queued messages
       * @param lock the token of lock()
       * @return the number of messages in the queue
       */
      [[nodiscard]] std::size_t size(const Lock &lock) const;
   };

   /**
    * @brief The received queue of a handle: one entry per message ready for cl_commlib_receive_message()
    *
    * Replaces the receive half of the application message queue on top of the raw list; first in, first out.
    * An entry names the connection the message arrived on. The connection stays valid as long as the caller
    * holds the messages ready mutex of the handle, because cl_connection_list_destroy_connections_to_close()
    * takes it before it frees a connection: the entries of a closed connection are moved to the carrier of its
    * ready messages (CS-3627), a carrier is freed only when it has no entry left. The lock is handed out with lock()
    * and the members take the guard as a token. The mutex is not recursive.
    */
   class ReceivedMessageQueue {
   public:
      /** @brief A guard of the queue mutex, the token the member functions require */
      using Lock = std::unique_lock<std::mutex>;

   private:
      mutable std::mutex mutex_;                    ///< guards entries_
      std::deque<Connection *> entries_;   ///< the connections of the ready messages, oldest first

      /**
       * @brief Abort if a token does not hold the mutex of this queue
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

   public:
      ReceivedMessageQueue() = default;
      ReceivedMessageQueue(const ReceivedMessageQueue &) = delete;
      ReceivedMessageQueue &operator=(const ReceivedMessageQueue &) = delete;

      /**
       * @brief Lock the queue
       * @return the guard; unlock() or its end releases the queue
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief Note a ready message of a connection at the end
       * @param lock the token of lock()
       * @param connection the connection the message arrived on
       * @return nothing
       * @throw std::bad_alloc if the queue cannot grow
       */
      void push(const Lock &lock, Connection *connection);

      /**
       * @brief Remove the oldest entry of a connection
       * @param lock the token of lock()
       * @param connection the connection
       * @return true if the connection had an entry
       */
      bool remove_first(const Lock &lock, const Connection *connection);

      /**
       * @brief Let every entry of a connection name another connection instead, at its place (CS-3627)
       * @param lock the token of lock()
       * @param from the connection whose entries change
       * @param to the connection they name afterwards
       * @return the number of entries changed
       */
      std::size_t replace(const Lock &lock, const Connection *from, Connection *to);

      /**
       * @brief The entries
       * @param lock the token of lock(); the reference is valid only while it holds the mutex and the queue
       *        is not changed
       * @return the connections of the ready messages, oldest first, one per message
       */
      [[nodiscard]] const std::deque<Connection *> &entries(const Lock &lock) const;

      /**
       * @brief A copy of the entries, for a walk that removes entries on its way
       * @param lock the token of lock()
       * @return the connections of the ready messages, oldest first, one per message
       * @throw std::bad_alloc if memory runs out
       */
      [[nodiscard]] std::vector<Connection *> snapshot(const Lock &lock) const;

      /**
       * @brief Number of entries
       * @param lock the token of lock()
       * @return the number of ready messages noted
       */
      [[nodiscard]] std::size_t size(const Lock &lock) const;
   };

} // namespace ocs::comm
