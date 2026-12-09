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
 * @brief Module test of ocs::comm::ConnectionList, the connection list of a handle (CS-3262)
 *
 * Pins what the commlib will rely on once `handle->connection_list` is converted: the order, lookup by endpoint
 * through the index and along the list, the uniqueness of an endpoint key, late indexing of an accepted
 * connection, removal during a walk and in one sweep, rotation, the validity marks the fix of CS-3439 will use,
 * and a list that several threads change, walk and sweep under its lock.
 */

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>

#include "uti/sge_stdlib.h"

#include "comm/lists/cl_errors.h"
#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_connection_list.h"
#include "comm/cl_xml_parsing.h"
#include "comm/ocs_ConnectionList.h"

#include "ocs_module_test.h"

namespace {
   /** @brief A connection object with a remote endpoint, enough for the list; it is never opened */
   class TestConnection {
      cl_com_connection_t connection_{};   ///< the connection, all zero but its remote endpoint

   public:
      /**
       * @brief Make a connection to a peer
       * @param name the component name of the peer
       * @param id the component id of the peer
       */
      TestConnection(const char *name, const unsigned long id) {
         in_addr addr{};
         addr.s_addr = htonl(INADDR_LOOPBACK);
         connection_.remote = cl_com_create_endpoint("localhost", name, id, &addr);
      }

      /** @brief Not copyable: it owns its remote endpoint */
      TestConnection(const TestConnection &) = delete;
      /**
       * @brief Not copyable: it owns its remote endpoint
       * @return nothing, deleted
       */
      TestConnection &operator=(const TestConnection &) = delete;

      /** @brief Free the remote endpoint */
      ~TestConnection() {
         cl_com_free_endpoint(&connection_.remote);
      }

      /**
       * @brief The connection
       * @return the connection object
       */
      cl_com_connection_t *get() {
         return &connection_;
      }

      /**
       * @brief Drop the key of the remote endpoint, as for a peer whose endpoint is not resolved yet
       * @return nothing
       */
      void drop_key() {
         sge_free(&connection_.remote->hash_id);
      }

      /**
       * @brief Give the remote endpoint another component id and the key that goes with it
       * @param id the new component id
       * @return nothing
       */
      void set_id(const unsigned long id) {
         connection_.remote->comp_id = id;
         sge_free(&connection_.remote->hash_id);
         connection_.remote->hash_id = cl_create_endpoint_string(connection_.remote);
      }
   };

   /**
    * @brief Make connections to peers named alike with ids 1..n
    * @param name the component name
    * @param count how many
    * @return the connections
    */
   std::vector<std::unique_ptr<TestConnection>>
   ocs_test_connections(const char *name, const int count) {
      std::vector<std::unique_ptr<TestConnection>> connections;
      for (int i = 0; i < count; ++i) {
         connections.push_back(std::make_unique<TestConnection>(name, static_cast<unsigned long>(i + 1)));
      }
      return connections;
   }

   /**
    * @brief Take every connection out of a list, so that it can be destroyed after the test objects
    * @param list the list
    * @return nothing
    */
   void
   ocs_test_empty(ocs::comm::ConnectionList &list) {
      const ocs::comm::ConnectionList::Lock lock = list.lock();
      [[maybe_unused]] auto taken = list.take_if(lock, [](cl_com_connection_t *) noexcept { return true; });
   }
} // namespace

/**
 * @brief Order, lookup by key and along the list, removal, refused arguments
 * @return nothing; CHECK records the results
 */
static void
test_basics() {
   ocs::comm::ConnectionList list;
   auto connections = ocs_test_connections("execd", 3);
   {
      const ocs::comm::ConnectionList::Lock lock = list.lock();
      CHECK(1, "an empty list is empty and finds nothing",
            list.empty(lock) && list.size(lock) == 0 && list.find(lock, connections[0]->get()->remote) == nullptr);
      bool all_ok = true;
      for (auto &connection : connections) {
         all_ok = all_ok && list.append(lock, connection->get()) == CL_RETVAL_OK;
      }
      bool in_order = list.size(lock) == 3;
      int i = 0;
      for (cl_com_connection_t *connection : list.connections(lock)) {
         in_order = in_order && connection == connections[i++]->get();
      }
      CHECK(2, "appending keeps the order", all_ok && in_order);
      CHECK(3, "a connection is found under its endpoint key",
            list.find(lock, connections[1]->get()->remote) == connections[1]->get());

      cl_com_endpoint_t *without_key = cl_com_dup_endpoint(connections[2]->get()->remote);
      sge_free(&without_key->hash_id);
      CHECK(4, "an endpoint without a key is found along the list",
            list.find(lock, without_key) == connections[2]->get());
      cl_com_free_endpoint(&without_key);

      const int null_appended = list.append(lock, nullptr);
      const int twice_appended = list.append(lock, connections[0]->get());
      CHECK(5, "nullptr and a connection in the list already are refused",
            null_appended == CL_RETVAL_PARAMS && twice_appended == CL_RETVAL_PARAMS && list.size(lock) == 3);
      const bool removed = list.remove(lock, connections[1]->get());
      CHECK(6, "a connection is removed from the middle, the index forgets it",
            removed && list.size(lock) == 2 && !list.contains(lock, connections[1]->get()) &&
            list.find(lock, connections[1]->get()->remote) == nullptr &&
            list.connections(lock).front() == connections[0]->get() &&
            list.connections(lock).back() == connections[2]->get());
      CHECK(7, "a connection that is not in the list is not removed", !list.remove(lock, connections[1]->get()));
      list.poll_state(lock).select_not_called_count = 2;
      list.poll_state(lock).last_nr_of_descriptors = 5;
      CHECK(8, "the poll bookkeeping starts at zero and keeps what is written",
            list.poll_state(lock).select_not_called_count == 2 && list.poll_state(lock).last_nr_of_descriptors == 5);
   }
   CHECK(9, "size() without a lock of the caller counts", list.size() == 2);
   ocs_test_empty(list);
}

/**
 * @brief One connection per endpoint key, late indexing, a changed and a dropped key
 * @return nothing; CHECK records the results
 */
static void
test_index() {
   ocs::comm::ConnectionList list;
   TestConnection first("qmaster", 1);
   TestConnection twin("qmaster", 1);
   TestConnection accepted("client", 7);
   accepted.drop_key();
   const ocs::comm::ConnectionList::Lock lock = list.lock();

   const int first_appended = list.append(lock, first.get());
   const int twin_appended = list.append(lock, twin.get());
   CHECK(11, "a second connection to the same endpoint is refused and leaves no trace",
         first_appended == CL_RETVAL_OK && twin_appended == CL_RETVAL_ENDPOINT_NOT_UNIQUE && list.size(lock) == 1 &&
         !list.contains(lock, twin.get()) && list.find(lock, first.get()->remote) == first.get());

   const int accepted_appended = list.append(lock, accepted.get());
   const bool nothing_indexed = list.index(lock, accepted.get());
   CHECK(12, "an accepted connection without a key is appended without an index entry",
         accepted_appended == CL_RETVAL_OK && nothing_indexed && list.size(lock) == 2);
   accepted.set_id(7);
   const bool indexed = list.index(lock, accepted.get());
   CHECK(13, "once its endpoint is known it is indexed and found",
         indexed && list.find(lock, accepted.get()->remote) == accepted.get());
   const bool indexed_again = list.index(lock, accepted.get());
   CHECK(14, "indexing again under the same key changes nothing",
         indexed_again && list.find(lock, accepted.get()->remote) == accepted.get());

   cl_com_endpoint_t *old_endpoint = cl_com_dup_endpoint(accepted.get()->remote);
   accepted.set_id(8);
   const bool reindexed = list.index(lock, accepted.get());
   CHECK(15, "a connection is indexed again under a changed key, the old key is dropped",
         reindexed && list.find(lock, accepted.get()->remote) == accepted.get() &&
         list.find(lock, old_endpoint) == nullptr);
   cl_com_free_endpoint(&old_endpoint);

   TestConnection other("client", 9);
   [[maybe_unused]] const int appended = list.append(lock, other.get());
   other.set_id(8);
   CHECK(16, "indexing refuses a key another connection holds, the connection stays under its old key",
         !list.index(lock, other.get()) && list.find(lock, other.get()->remote) == accepted.get());
   CHECK(17, "indexing a connection that is not in the list fails", !list.index(lock, twin.get()));

   // remove a connection whose endpoint key was freed meanwhile: the list keeps its own copy of the key
   accepted.drop_key();
   const bool removed = list.remove(lock, accepted.get());
   CHECK(18, "a connection whose key was freed is removed with its index entry, the key is free again",
         removed && list.index(lock, other.get()) && list.find(lock, other.get()->remote) == other.get());
   list.remove(lock, first.get());
   list.remove(lock, other.get());
   CHECK(19, "the list is empty again", list.empty(lock));
}

/**
 * @brief Removal during a walk, the sweep of connections to close, rotation
 * @return nothing; CHECK records the results
 */
static void
test_walk() {
   ocs::comm::ConnectionList list;
   auto connections = ocs_test_connections("shepherd", 8);
   const ocs::comm::ConnectionList::Lock lock = list.lock();
   for (auto &connection : connections) {
      [[maybe_unused]] const int ret = list.append(lock, connection->get());
   }

   // erase every second connection while walking
   const ocs::comm::ConnectionList::Connections &walked = list.connections(lock);
   int seen = 0;
   int index = 0;
   for (auto it = walked.cbegin(); it != walked.cend();) {
      ++seen;
      if (index++ % 2 == 0) {
         it = list.erase(lock, it);
      } else {
         ++it;
      }
   }
   bool rest_in_order = list.size(lock) == 4;
   int expected = 1;
   for (cl_com_connection_t *connection : list.connections(lock)) {
      rest_in_order = rest_in_order && connection == connections[expected]->get() &&
                      list.find(lock, connection->remote) == connection;
      expected += 2;
   }
   CHECK(21, "the walk sees every connection although every second one is erased on the way", seen == 8);
   CHECK(22, "the connections not erased stay in order and indexed", rest_in_order &&
         list.find(lock, connections[0]->get()->remote) == nullptr);

   // rotate: the first goes to the end, an iterator to another connection stays valid
   const auto second = std::next(list.connections(lock).cbegin());
   list.rotate(lock);
   CHECK(23, "rotation moves the first connection to the end and keeps iterators valid",
         list.connections(lock).back() == connections[1]->get() && *second == connections[3]->get() &&
         list.connections(lock).front() == connections[3]->get());

   // sweep: the predicate sees every connection once and drives its state, accepted ones are taken out
   connections[5]->get()->connection_state = CL_CLOSING;
   connections[7]->get()->connection_state = CL_CLOSING;
   connections[7]->get()->is_read_selected = true;   // a polled connection must stay
   int calls = 0;
   const auto closing = [&calls](cl_com_connection_t *connection) noexcept {
      ++calls;
      if (connection->connection_state != CL_CLOSING) {
         return false;
      }
      connection->connection_sub_state = CL_COM_SHUTDOWN_DONE;
      return !connection->is_read_selected && !connection->is_write_selected;
   };
   const std::vector<cl_com_connection_t *> taken = list.take_if(lock, closing);
   CHECK(24, "the sweep calls the predicate once per connection and takes the accepted ones out of list and index",
         calls == 4 && taken.size() == 1 && taken[0] == connections[5]->get() && list.size(lock) == 3 &&
         list.find(lock, connections[5]->get()->remote) == nullptr &&
         connections[7]->get()->connection_sub_state == CL_COM_SHUTDOWN_DONE);
   while (!list.empty(lock)) {
      [[maybe_unused]] auto next = list.erase(lock, list.connections(lock).cbegin());
   }
}

/**
 * @brief Validity marks tell a connection seen before the mark from one appended at the same address later
 * @return nothing; CHECK records the results
 */
static void
test_marks() {
   ocs::comm::ConnectionList list;
   TestConnection stays("execd", 1);
   TestConnection reused("execd", 2);
   TestConnection later("execd", 3);
   ocs::comm::ConnectionList::Lock lock = list.lock();
   const ocs::comm::ConnectionList::Mark before = list.mark();
   [[maybe_unused]] int ret = list.append(lock, stays.get());
   ret = list.append(lock, reused.get());
   const ocs::comm::ConnectionList::Mark mark = list.mark();
   CHECK(31, "every append draws a serial, a mark covers the connections appended before it",
         mark == before + 2 && list.contains(lock, stays.get(), mark) && list.contains(lock, reused.get(), mark));
   CHECK(32, "a mark read before a connection was appended does not cover it",
         !list.contains(lock, stays.get(), before));
   lock.unlock();

   // what receive_message() will see between releasing its locks and taking the connection list lock
   lock.lock();
   list.remove(lock, reused.get());
   CHECK(33, "a connection that left the list is not valid", !list.contains(lock, reused.get(), mark));
   ret = list.append(lock, reused.get());   // the same address, appended again: another connection
   ret = list.append(lock, later.get());
   CHECK(34, "a connection appended at the same address after the mark is not valid, the plain check is fooled",
         !list.contains(lock, reused.get(), mark) && list.contains(lock, reused.get()) &&
         !list.contains(lock, later.get(), mark));
   CHECK(35, "a connection that stayed is still valid", list.contains(lock, stays.get(), mark));
   lock.unlock();
   ocs_test_empty(list);
}

/**
 * @brief Threads append, remove, walk, look up, sweep and validate marks at the same time
 *
 * Each mutator owns its connections and knows which of them are in the list, so every result can be checked.
 * The walkers check that the list and its index agree and rotate. The sweeper owns connections of its own that
 * it takes out with take_if() and appends again. The validator plays receive_message() of CS-3439 against a
 * partner that removes and appends the same connection object.
 *
 * @return nothing; CHECK records the results
 */
static void
test_threads() {
   constexpr int MUTATORS = 4;
   constexpr int PER_MUTATOR = 32;
   constexpr int ROUNDS = 2000;
   constexpr int SWEEPS = 400;
   constexpr int VALIDATIONS = 2000;
   ocs::comm::ConnectionList list;

   std::vector<std::vector<std::unique_ptr<TestConnection>>> owned;
   for (int t = 0; t < MUTATORS; ++t) {
      owned.push_back(ocs_test_connections(("mutator" + std::to_string(t)).c_str(), PER_MUTATOR));
   }
   auto swept = ocs_test_connections("swept", 16);
   TestConnection validated("validated", 1);

   std::atomic<bool> stop{false};
   std::atomic<int> mutator_errors{0};
   std::atomic<int> walker_errors{0};
   std::atomic<long> walks{0};
   std::atomic<int> sweeper_errors{0};
   std::atomic<int> validator_errors{0};
   std::atomic<int> validations_true{0};
   std::atomic<int> validations_false{0};
   unsigned long generation = 0;   // changed and read under the list lock: even while validated is in the list
   bool hold = false;              // set under the list lock: the partner leaves validated in the list

   {
      const ocs::comm::ConnectionList::Lock lock = list.lock();
      [[maybe_unused]] const int ret = list.append(lock, validated.get());
   }

   std::vector<std::thread> threads;
   for (int t = 0; t < MUTATORS; ++t) {
      threads.emplace_back([&list, &owned, &mutator_errors, t] {
         std::vector<bool> in_list(PER_MUTATOR, false);
         unsigned int seed = 17 + t;
         for (int round = 0; round < ROUNDS; ++round) {
            const int i = static_cast<int>(rand_r(&seed) % PER_MUTATOR);
            cl_com_connection_t *connection = owned[t][i]->get();
            const ocs::comm::ConnectionList::Lock lock = list.lock();
            if (list.find(lock, connection->remote) != (in_list[i] ? connection : nullptr) ||
                list.contains(lock, connection) != in_list[i]) {
               ++mutator_errors;
            }
            if (!in_list[i]) {
               if (list.append(lock, connection) != CL_RETVAL_OK) {
                  ++mutator_errors;
               }
               in_list[i] = true;
            } else if (round % 3 == 0) {
               // take it out by a walk, as the commlib does when it meets the connection on the way
               const auto &connections = list.connections(lock);
               bool erased = false;
               for (auto it = connections.cbegin(); it != connections.cend();) {
                  if (*it == connection) {
                     it = list.erase(lock, it);
                     erased = true;
                  } else {
                     ++it;
                  }
               }
               in_list[i] = false;
               if (!erased) {
                  ++mutator_errors;
               }
            } else {
               if (!list.remove(lock, connection)) {
                  ++mutator_errors;
               }
               in_list[i] = false;
            }
         }
         const ocs::comm::ConnectionList::Lock lock = list.lock();
         for (int i = 0; i < PER_MUTATOR; ++i) {
            if (in_list[i] && !list.remove(lock, owned[t][i]->get())) {
               ++mutator_errors;
            }
         }
      });
   }
   for (int w = 0; w < 2; ++w) {
      threads.emplace_back([&list, &stop, &walker_errors, &walks] {
         while (!stop.load()) {
            // the mutex is not fair and a walk is long: leave the others time to get it
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            const ocs::comm::ConnectionList::Lock lock = list.lock();
            std::size_t count = 0;
            for (cl_com_connection_t *connection : list.connections(lock)) {
               ++count;
               if (list.find(lock, connection->remote) != connection) {
                  ++walker_errors;
               }
            }
            if (count != list.size(lock)) {
               ++walker_errors;
            }
            list.rotate(lock);
            ++walks;
         }
      });
   }
   threads.emplace_back([&list, &swept, &sweeper_errors] {
      for (int sweep = 0; sweep < SWEEPS; ++sweep) {
         const ocs::comm::ConnectionList::Lock lock = list.lock();
         for (auto &connection : swept) {
            if (list.append(lock, connection->get()) != CL_RETVAL_OK) {
               ++sweeper_errors;
            }
         }
         const auto own = [](cl_com_connection_t *connection) noexcept {
            return strcmp(connection->remote->comp_name, "swept") == 0;
         };
         const std::vector<cl_com_connection_t *> taken = list.take_if(lock, own);
         if (taken.size() != swept.size()) {
            ++sweeper_errors;
         }
      }
   });
   threads.emplace_back([&list, &validated, &stop, &generation, &hold] {
      while (!stop.load()) {
         {
            const ocs::comm::ConnectionList::Lock lock = list.lock();
            if (hold) {
               continue;
            }
            list.remove(lock, validated.get());
            ++generation;
         }
         std::this_thread::yield();
         {
            const ocs::comm::ConnectionList::Lock lock = list.lock();
            [[maybe_unused]] const int ret = list.append(lock, validated.get());
            ++generation;
         }
         std::this_thread::yield();
      }
   });
   threads.emplace_back([&list, &validated, &generation, &hold, &validator_errors, &validations_true,
                         &validations_false] {
      int done = 0;
      while (done < VALIDATIONS) {
         ocs::comm::ConnectionList::Lock lock = list.lock();
         if (generation % 2 != 0) {
            lock.unlock();
            std::this_thread::yield();
            continue;   // not in the list: no message could be queued for it
         }
         const unsigned long seen = generation;
         const ocs::comm::ConnectionList::Mark mark = list.mark();
         // an even validation holds the partner off, an odd one waits until the partner appended it again
         const bool held = done % 2 == 0;
         hold = held;
         lock.unlock();
         do {
            std::this_thread::yield();
            lock.lock();
            if (held || generation >= seen + 2) {
               break;
            }
            lock.unlock();
         } while (true);
         hold = false;
         const bool valid = list.contains(lock, validated.get(), mark);
         if (valid != (generation == seen)) {
            ++validator_errors;
         }
         ++(valid ? validations_true : validations_false);
         ++done;
      }
   });

   // the mutators, the sweeper and the validator end by themselves; then the endless ones are stopped
   for (int t = 0; t < MUTATORS; ++t) {
      threads[t].join();
   }
   threads[MUTATORS + 2].join();
   threads[MUTATORS + 4].join();
   stop.store(true);
   threads[MUTATORS].join();
   threads[MUTATORS + 1].join();
   threads[MUTATORS + 3].join();

   printf("validations: %d valid, %d invalid; walks: %ld\n", validations_true.load(), validations_false.load(),
          walks.load());
   CHECK(41, "every append, removal and lookup of the mutators gives what they expect", mutator_errors.load() == 0);
   CHECK(42, "the walkers always find list and index in agreement", walker_errors.load() == 0 && walks.load() > 0);
   CHECK(43, "the sweeper takes exactly its own connections out in every sweep", sweeper_errors.load() == 0);
   CHECK(44, "a mark is valid exactly when the connection was not taken out and appended again in between",
         validator_errors.load() == 0 && validations_true.load() + validations_false.load() == VALIDATIONS &&
         validations_true.load() >= VALIDATIONS / 2 && validations_false.load() >= VALIDATIONS / 2);
   {
      const ocs::comm::ConnectionList::Lock lock = list.lock();
      CHECK(45, "only the validated connection is left, the partner always ends with an append",
            list.size(lock) == 1 && list.connections(lock).front() == validated.get());
   }
   ocs_test_empty(list);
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
      {"CLIST-01", "order, lookup, removal",
       "the list keeps the order, finds a connection by its endpoint key and along the list, removes from the middle",
       {"append three connections", "look them up with and without key", "remove the middle one and a missing one"},
       "order, lookups, sizes and the poll bookkeeping are as expected",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9}, test_basics},
      {"CLIST-02", "endpoint index",
       "one connection per endpoint key, late indexing of an accepted connection, a changed and a freed key",
       {"append two connections to one endpoint", "index an accepted connection once its endpoint is known",
        "change its key, then free it and remove the connection"},
       "duplicates are refused without a trace, the index follows the key and frees it on removal",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19}, test_index},
      {"CLIST-03", "removal during a walk, sweep, rotation",
       "connections erased during a walk or swept with take_if() leave the walk and the rest of the list intact",
       {"erase every second of eight connections during a walk", "rotate", "sweep the closing connections"},
       "the walk sees all eight, the rest stays in order and indexed, a polled connection stays",
       {}, {21, 22, 23, 24}, test_walk},
      {"CLIST-04", "validity marks",
       "a mark tells the connection seen before it from one appended at the same address later (CS-3439)",
       {"append two connections and read a mark", "remove one and append it again"},
       "only connections appended before the mark and never taken out are valid",
       {}, {31, 32, 33, 34, 35}, test_marks},
      {"CLIST-05", "threads under the lock",
       "mutators, walkers, a sweeper and a mark validator work on one list at the same time",
       {"four mutators append, remove and erase their own connections", "two walkers check list and index",
        "a sweeper appends and sweeps its own connections",
        "a validator checks marks against a partner, holding the partner off every second time and waiting for its "
        "append the other times"},
       "no thread sees an unexpected result",
       {}, {41, 42, 43, 44, 45}, test_threads},
   });
   cl_com_cleanup_commlib();
   return ret;
}
