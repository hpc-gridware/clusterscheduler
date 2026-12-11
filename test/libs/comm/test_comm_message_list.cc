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
 * @brief Module test of ocs::comm::MessageList, the message list of a connection (CS-3262)
 *
 * Pins what the commlib relies on: the order of the messages, the newest message as the one a read continues,
 * removal from the middle with the insert and remove times noted, removal during a walk leaving the other
 * messages in place, taking the oldest message out to empty a list, and a list that several threads change
 * under its lock.
 */

#include <cstdio>
#include <thread>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_MessageList.h"

#include "ocs_module_test.h"

namespace {
   /**
    * @brief Make an empty message
    * @return the message; free it with cl_com_free_message()
    */
   cl_com_message_t *
   ocs_test_message() {
      cl_com_message_t *message = nullptr;
      cl_com_create_message(&message);
      return message;
   }

   /**
    * @brief Free the messages of a vector
    * @param messages the messages
    * @return nothing
    */
   void
   ocs_test_free(std::vector<cl_com_message_t *> &messages) {
      for (cl_com_message_t *&message : messages) {
         cl_com_free_message(&message);
      }
      messages.clear();
   }
} // namespace

/**
 * @brief Order, newest message, removal with times, taking the oldest out
 * @return nothing; CHECK records the results
 */
static void
test_basics() {
   ocs::comm::MessageList list;
   std::vector<cl_com_message_t *> messages{ocs_test_message(), ocs_test_message(), ocs_test_message()};
   {
      const ocs::comm::MessageList::Lock lock = list.lock();
      CHECK(1, "an empty list has no newest message and no oldest to take",
            list.last(lock) == nullptr && list.take_first(lock) == nullptr && list.size(lock) == 0);
      for (cl_com_message_t *message : messages) {
         list.append(lock, message);
      }
      CHECK(2, "appending notes the insert time and keeps the order",
            messages[0]->message_insert_time.tv_sec != 0 && list.messages(lock).front() == messages[0] &&
            list.last(lock) == messages[2] && list.size(lock) == 3);
      const bool removed = list.remove(lock, messages[1]);
      CHECK(3, "a message is removed from the middle and its remove time is noted",
            removed && messages[1]->message_remove_time.tv_sec != 0 && list.size(lock) == 2);
      CHECK(4, "a message that is not in the list is not removed", !list.remove(lock, messages[1]));
      cl_com_message_t *first = list.take_first(lock);
      CHECK(5, "taking the oldest returns it and leaves the newest", first == messages[0] && list.size(lock) == 1 &&
            list.last(lock) == messages[2]);
   }
   CHECK(6, "size() without a lock of the caller counts", list.size() == 1);
   {
      const ocs::comm::MessageList::Lock lock = list.lock();
      [[maybe_unused]] cl_com_message_t *rest = list.take_first(lock);
   }
   ocs_test_free(messages);
}

/**
 * @brief Removing during a walk, as the close of a connection and the timeout sweep do
 * @return nothing; CHECK records the results
 */
static void
test_remove_while_walking() {
   ocs::comm::MessageList list;
   std::vector<cl_com_message_t *> messages;
   for (int i = 0; i < 6; ++i) {
      messages.push_back(ocs_test_message());
   }
   const ocs::comm::MessageList::Lock lock = list.lock();
   for (cl_com_message_t *message : messages) {
      list.append(lock, message);
   }
   // remove every second message while walking, the iterator moves on first
   const ocs::comm::MessageList::Messages &walked = list.messages(lock);
   int seen = 0;
   int index = 0;
   for (auto it = walked.begin(); it != walked.end();) {
      cl_com_message_t *message = *it;
      ++it;
      ++seen;
      if (index++ % 2 == 0) {
         list.remove(lock, message);
      }
   }
   bool rest_in_order = list.size(lock) == 3;
   int expected = 1;
   for (cl_com_message_t *message : list.messages(lock)) {
      rest_in_order = rest_in_order && message == messages[expected];
      expected += 2;
   }
   CHECK(11, "the walk sees every message although every second one is removed on the way", seen == 6);
   CHECK(12, "the messages not removed stay in their order", rest_in_order);
   while (list.take_first(lock) != nullptr) {
   }
   ocs_test_free(messages);
}

/**
 * @brief Threads append and remove under the lock, nothing is lost
 * @return nothing; CHECK records the results
 */
static void
test_threads() {
   constexpr int THREADS = 4;
   constexpr int PER_THREAD = 2000;
   ocs::comm::MessageList list;
   std::vector<std::vector<cl_com_message_t *>> owned(THREADS);
   for (auto &messages : owned) {
      for (int i = 0; i < PER_THREAD; ++i) {
         messages.push_back(ocs_test_message());
      }
   }
   std::vector<std::thread> threads;
   for (int t = 0; t < THREADS; ++t) {
      threads.emplace_back([&list, &owned, t] {
         for (int i = 0; i < PER_THREAD; ++i) {
            const ocs::comm::MessageList::Lock lock = list.lock();
            list.append(lock, owned[t][i]);
            if (i % 2 == 1) {
               list.remove(lock, owned[t][i - 1]);
            }
         }
      });
   }
   for (std::thread &thread : threads) {
      thread.join();
   }
   CHECK(21, "every thread's appends and removals arrive, half of the messages stay",
         list.size() == static_cast<std::size_t>(THREADS * PER_THREAD / 2));
   {
      const ocs::comm::MessageList::Lock lock = list.lock();
      while (list.take_first(lock) != nullptr) {
      }
   }
   for (auto &messages : owned) {
      ocs_test_free(messages);
   }
}

/**
 * @brief Which messages hold up the close of their connection (CS-3458) [T31-T34]
 * @return nothing; CHECK records the results
 */
static void
test_size_holding_close() {
   ocs::comm::MessageList list;
   CHECK(31, "an empty list holds nothing up", list.size_holding_close() == 0);

   std::vector<cl_com_message_t *> messages{ocs_test_message(), ocs_test_message(), ocs_test_message(),
                                            ocs_test_message()};
   messages[0]->message_state = CL_MS_READY;                // not sent completely yet
   messages[1]->message_state = CL_MS_PROTOCOL;             // sent, waits for its acknowledge
   messages[2]->message_state = CL_MS_PROTOCOL;             // acknowledged, nobody waits for it
   messages[2]->message_ack_flag = 1;
   messages[3]->message_state = CL_MS_PROTOCOL;             // acknowledged, a thread waits for it
   messages[3]->message_ack_flag = 1;
   messages[3]->message_ack_awaited = true;
   {
      const ocs::comm::MessageList::Lock lock = list.lock();
      for (cl_com_message_t *message : messages) {
         list.append(lock, message);
      }
   }
   CHECK(32, "a message not sent yet, one waiting for its acknowledge and an awaited acknowledged one hold up the "
             "close, an acknowledged one nobody waits for does not",
         list.size_holding_close() == 3 && list.size() == 4);
   messages[3]->message_ack_awaited = false;
   CHECK(33, "once nobody waits for it, the acknowledged message no longer holds up the close",
         list.size_holding_close() == 2);
   messages[1]->message_ack_flag = 1;
   messages[0]->message_state = CL_MS_PROTOCOL;
   messages[0]->message_ack_flag = 1;
   CHECK(34, "a list of acknowledged messages nobody waits for holds nothing up", list.size_holding_close() == 0);
   {
      const ocs::comm::MessageList::Lock lock = list.lock();
      while (list.take_first(lock) != nullptr) {
      }
   }
   ocs_test_free(messages);
}

/**
 * @brief Run the scenarios
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, else 1
 */
int main(int argc, char *argv[]) {
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_WARNING, nullptr);
   const int ret = ocs::module_test::run(argc, argv, {
      {"MLIST-01", "order, newest message, removal and times",
       "the list keeps the order, gives the newest message, removes from the middle and notes the times",
       {"append three messages", "remove the middle one, then one that is not there", "take the oldest out"},
       "insert and remove times are set, sizes and messages are as expected",
       {}, {1, 2, 3, 4, 5, 6}, test_basics},
      {"MLIST-02", "removal during a walk",
       "a message removed while the list is walked leaves the iterator to the next message valid",
       {"append six messages", "walk and remove every second one, moving the iterator on first"},
       "the walk sees all six, the three left stay in order",
       {}, {11, 12}, test_remove_while_walking},
      {"MLIST-03", "threads under the lock",
       "appends and removals of four threads under the list lock all take effect",
       {"four threads each append 2000 messages and remove every second one again"},
       "4000 messages are left",
       {}, {21}, test_threads},
      {"MLIST-04", "messages that hold up a close (CS-3458)",
       "size_holding_close() counts every message except the acknowledged ones nobody waits for",
       {"append a message not sent yet, one waiting for its acknowledge, an acknowledged one and an acknowledged "
        "one a thread waits for", "change the flags"},
       "the counts follow the flags",
       {}, {31, 32, 33, 34}, test_size_holding_close},
   });
   cl_com_cleanup_commlib();
   return ret;
}
