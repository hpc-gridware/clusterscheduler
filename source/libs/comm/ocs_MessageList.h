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
 * @brief The messages queued at a connection, on a std::list (CS-3262)
 *
 * Lives beside the commlib rather than in lists/, because it works on #cl_com_message_t.
 */

#include <cstddef>
#include <list>
#include <mutex>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /**
    * @brief The messages of one direction of a connection
    *
    * Replaces the message lists on top of the raw list. The list does not own the messages: whoever takes a
    * message out frees it, the list only keeps the order. A std::list is used because messages leave from the
    * middle (a matching response, a timed out message) while the walk over the list goes on, and because
    * an iterator to another message stays valid when one is removed.
    *
    * The commlib holds the list lock over whole regions and nests it with other locks (see
    * @ref commlib_lock_order), so the lock is handed out with lock() and the functions that need it take the
    * guard as a token. size() locks by itself. The mutex is not recursive, as the raw list mutex was not.
    */
   class MessageList {
   public:
      /** @brief A guard of the list mutex, the token the locked member functions require */
      using Lock = std::unique_lock<std::mutex>;
      /** @brief The messages, oldest first */
      using Messages = std::list<cl_com_message_t *>;

   private:
      mutable std::mutex mutex_;   ///< guards messages_
      Messages messages_;          ///< the messages, oldest first

      /**
       * @brief Abort if a token does not hold the mutex of this list
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

   public:
      MessageList() = default;
      MessageList(const MessageList &) = delete;
      MessageList &operator=(const MessageList &) = delete;

      /**
       * @brief Lock the list
       * @return the guard; unlock() or its end releases the list
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief Add a message at the end and note the time it was added
       * @param lock the token of lock()
       * @param message the message, not nullptr; the list does not take it over
       * @return nothing
       * @throw std::bad_alloc if no list node can be had
       */
      void append(const Lock &lock, cl_com_message_t *message);

      /**
       * @brief Take a message out and note the time it was taken out
       *
       * Iterators to the other messages stay valid.
       *
       * @param lock the token of lock()
       * @param message the message
       * @return true if it was in the list
       */
      bool remove(const Lock &lock, cl_com_message_t *message);

      /**
       * @brief Take the oldest message out, without noting a time
       * @param lock the token of lock()
       * @return the message, or nullptr for an empty list; the caller frees it
       */
      [[nodiscard]] cl_com_message_t *take_first(const Lock &lock);

      /**
       * @brief The newest message
       * @param lock the token of lock()
       * @return the message, or nullptr for an empty list
       */
      [[nodiscard]] cl_com_message_t *last(const Lock &lock) const;

      /**
       * @brief The messages, oldest first
       * @param lock the token of lock(); the reference is valid only while it holds the mutex
       * @return the messages
       */
      [[nodiscard]] const Messages &messages(const Lock &lock) const;

      /**
       * @brief Number of messages, under a lock of its own
       * @return the number of messages in the list
       */
      [[nodiscard]] std::size_t size() const;

      /**
       * @brief Number of messages, for a caller that holds the lock
       * @param lock the token of lock()
       * @return the number of messages in the list
       */
      [[nodiscard]] std::size_t size(const Lock &lock) const;

      /**
       * @brief Number of messages that still hold up the close of their connection, under a lock of its own
       *
       * A sent message whose acknowledge arrived only waits for the application to check it with
       * cl_commlib_check_for_ack(); the close handshake does not wait for that (CS-3458), unless a thread waits for
       * the acknowledgement (cl_com_message_t::message_ack_awaited). A SIM whose SIRM arrived still counts; the
       * endpoint status check takes it out.
       *
       * @return the number of messages in the list except the acknowledged protocol messages nobody waits for
       */
      [[nodiscard]] std::size_t size_holding_close() const;
   };

} // namespace ocs::comm
