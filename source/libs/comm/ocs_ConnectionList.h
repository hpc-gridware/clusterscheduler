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
 * @brief The connections of a commlib handle, on a std::list with an endpoint index (CS-3262)
 *
 * Lives beside the commlib rather than in lists/, because it works on #cl_com_connection_t and
 * #cl_com_endpoint_t.
 */

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include <version>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /**
    * @brief The connections of one handle, the replacement of `handle->connection_list`
    *
    * Replaces the connection list on top of the raw list. It keeps the connections in their order, finds a
    * connection by the endpoint of its peer through an index, and carries the poll bookkeeping of the TCP
    * framework. The list does not own the connections: whoever takes a connection out closes and frees it, the
    * list only references it.
    *
    * <b>Order and iteration.</b> The connections are kept on a std::list, because the commlib walks the list
    * and takes connections out on the way, and because an iterator to another connection stays valid when one
    * is taken out. connections() gives the list for a walk under the lock; erase() takes the connection at an
    * iterator out and gives the iterator to the next one, so a walk may remove the connection it stands on.
    * rotate() moves the first connection to the end without invalidating any iterator; the read and write
    * paths do that after a round, so that no connection is always served first.
    *
    * <b>Lookup.</b> A connection whose remote endpoint carries a key (`hash_id`, built by
    * cl_create_endpoint_string()) is indexed under that key when it is appended. An accepted connection learns
    * its endpoint only from the connect message of its peer; it is indexed later with index(). The index holds
    * one connection per key: append() and index() refuse a key that another connection holds, so a connection
    * can always be found and taken out again (CS-3347). The list keeps its own copy of the key a connection was
    * indexed under, so the entry is found and dropped also after the endpoint's `hash_id` was changed or cleared.
    * find() takes an EndpointKey, which only views the names, so a lookup copies nothing; it looks the key up in
    * the index, and an endpoint without a key is searched along the list with cl_com_compare_endpoints().
    *
    * <b>Connections to close.</b> The commlib does not free a connection the moment it closes: a thread may
    * still use it between two lock regions (a polled connection is flagged `is_read_selected` or
    * `is_write_selected`), and the received message queue of the handle may still name it. take_if() walks the
    * list once under the lock, lets a predicate drive the state of each connection and decide whether it can
    * go, and takes the ones it accepts out of list and index in one step. The caller releases the list lock and
    * then closes them under the messages ready mutex and the received message queue lock, as
    * cl_connection_list_destroy_connections_to_close() does.
    *
    * <b>Locking.</b> The commlib holds the list lock over whole regions and nests it with other locks, so the
    * lock is handed out with lock() and the functions that need it take the guard as a token; a token of
    * another mutex, or one that does not hold its mutex, aborts the process. size() and mark() need no token;
    * size() then reads a snapshot without the lock.
    * The mutex is not recursive, as the raw list mutex was not, and locking it cannot fail, so the error paths
    * of a failed list lock disappear with the conversion. In @ref commlib_lock_order the list is entry 4:
    * after `handle->connection_list_mutex`, before `handle->messages_ready_mutex`, the received message queue
    * and the message lists of a connection. The list itself takes no commlib lock; it only logs and, for an
    * endpoint without a key, compares host names, which may take the host list lock - a leaf lock that may be
    * taken under any of them.
    *
    * <b>Validity marks (CS-3439).</b> cl_commlib_receive_message() takes a message out of the received message
    * list of a connection while it holds the messages ready mutex and the received message queue lock. It sent
    * the acknowledge and ran the connection close message processing for that connection there, without the
    * connection list lock. Now that work runs behind the release of both locks and under the connection list
    * lock (ocs_commlib_acknowledge_received()), which the lock order allows only after the two are released.
    * Between the release and the new lock, the connection may have been closed and freed, and its address may even have
    * been reused for a new connection, so a plain "is this pointer in the list" would be fooled. Every append
    * therefore draws a serial number from a counter, and mark() reads the counter without any lock:
    * 1. while the messages ready mutex is held, the connection is alive (it is freed only under that mutex),
    *    and receive_message() reads `mark = list.mark()`;
    * 2. it releases the received message queue lock and the messages ready mutex;
    * 3. it takes `list.lock()` and calls `list.contains(lock, connection, mark)`: true only if the connection
    *    is in the list and was appended no later than the mark. A connection appended at a reused address
    *    after the old one was freed drew its serial after the mark, so it is rejected. A connection that has
    *    left the list is rejected as well;
    * 4. only then it sends the acknowledge and runs cl_com_handle_ccm_process() under the list lock (the send
    *    message list, entry 8, may be taken under it), and releases the list.
    * The argument holds because the connection's serial was drawn before the mark was read (it was appended
    * before a reader thread could queue it, and that chain runs through the list lock and the messages ready
    * mutex), and every later append happens after the connection was freed, which happens after step 1.
    * A connection taken out and appended again draws a new serial and fails the check against an older mark,
    * so the list is reordered only with rotate(), never by taking a connection out and appending it again.
    */
   class ConnectionList {
   public:
      /**
       * @brief A guard of the list mutex, the token the locked member functions require
       *
       * Unlike std::unique_lock, lock() on a held guard and unlock() on a released one do nothing, as with the
       * raw list guard the commlib used for the connection list before: its functions release and take the list
       * again on many paths, some of them early returns, and a second unlock must not end the process.
       */
      class Lock {
         std::unique_lock<std::mutex> guard_;   ///< the guard of the list mutex

         friend class ConnectionList;

         /**
          * @brief Take a mutex
          * @param mutex the mutex of the list
          */
         explicit Lock(std::mutex &mutex) : guard_(mutex) {
         }

         /**
          * @brief Guard a mutex without taking it yet
          * @param mutex the mutex of the list
          * @param defer std::defer_lock
          */
         Lock(std::mutex &mutex, const std::defer_lock_t defer) : guard_(mutex, defer) {
         }

      public:
         /** @brief Take the guard of another token over, which then holds nothing */
         Lock(Lock &&) noexcept = default;
         /**
          * @brief Not assignable: a token stays bound to its list
          * @return nothing, deleted
          */
         Lock &operator=(Lock &&) = delete;

         /**
          * @brief Take the list, if the guard does not hold it already
          * @return nothing
          */
         void lock() {
            if (!guard_.owns_lock()) {
               guard_.lock();
            }
         }

         /**
          * @brief Release the list, if the guard holds it
          * @return nothing
          */
         void unlock() {
            if (guard_.owns_lock()) {
               guard_.unlock();
            }
         }

         /**
          * @brief Whether the guard holds the list now
          * @return true if it does
          */
         [[nodiscard]] bool owns_lock() const noexcept {
            return guard_.owns_lock();
         }

         /**
          * @brief The mutex the guard belongs to
          * @return the mutex
          */
         [[nodiscard]] const std::mutex *mutex() const noexcept {
            return guard_.mutex();
         }
      };
      /** @brief The connections, in their order */
      using Connections = std::list<cl_com_connection_t *>;
      /** @brief A value of the serial counter, see mark() */
      using Mark = std::uint64_t;

      /** @brief The poll bookkeeping of ocs::comm::ConnectionPoll, guarded by the list lock */
      struct PollState {
         int last_nr_of_descriptors{0};    ///< how many descriptors the last poll() was sized for
         int select_not_called_count{0};   ///< how often poll() was skipped for lack of a usable descriptor
      };

   private:
      /** @brief Hash of an endpoint key that looks a C string up without making a std::string of it */
      struct KeyHash {
         using is_transparent = void;   ///< allows find() with a std::string_view

         /**
          * @brief Hash a key
          * @param key the key
          * @return its hash
          */
         std::size_t operator()(const std::string_view key) const noexcept {
            return std::hash<std::string_view>{}(key);
         }
      };

#if defined(__cpp_lib_generic_unordered_lookup)
      /** @brief A key to look up: a view where the library looks up without a std::string (C++20) */
      using LookupKey = std::string_view;
#else
      /** @brief A key to look up: a library without heterogeneous unordered lookup gets a std::string made */
      using LookupKey = std::string;
#endif

      /** @brief What the list knows about one of its connections */
      struct Entry {
         Connections::iterator position;   ///< where the connection stands in connections_
         Mark serial{0};                   ///< the serial drawn when it was appended
         std::string key;                  ///< the key it is indexed under, empty if it is not indexed
      };

      mutable std::mutex mutex_;                                        ///< guards everything but last_serial_
      Connections connections_;                                         ///< the connections, in their order
      std::unordered_map<const cl_com_connection_t *, Entry> entries_;  ///< every connection of connections_
      std::unordered_map<std::string, cl_com_connection_t *, KeyHash, std::equal_to<>> index_;   ///< key to connection
      PollState poll_state_;                                            ///< the poll bookkeeping
      std::atomic<Mark> last_serial_{0};                                ///< the serial drawn last
      std::atomic<std::size_t> count_{0};                               ///< connections_.size(), readable unlocked

      /**
       * @brief Abort if a token does not hold the mutex of this list
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

      /**
       * @brief The key of a connection's remote endpoint
       * @param connection the connection
       * @return the key, empty if the connection has no remote endpoint or the endpoint no key
       */
      static std::string_view endpoint_key(const cl_com_connection_t *connection);

      /**
       * @brief Log that a function of the list got no memory
       * @param function the function's name
       * @return nothing
       */
      static void log_no_memory(const char *function);

      /**
       * @brief Drop the index entry of a connection, if it has one
       * @param entry the connection's entry; its key is cleared
       * @return nothing
       */
      void unindex(Entry &entry);

      /**
       * @brief Take a connection out of list and index
       * @param found the connection's entry in entries_
       * @return the iterator to the connection after it in connections_
       */
      Connections::iterator take_out(std::unordered_map<const cl_com_connection_t *, Entry>::iterator found);

   public:
      /** @brief Create an empty list */
      ConnectionList() = default;
      /** @brief Not copyable: the list stands for the connections of one handle */
      ConnectionList(const ConnectionList &) = delete;
      /**
       * @brief Not copyable: the list stands for the connections of one handle
       * @return nothing, deleted
       */
      ConnectionList &operator=(const ConnectionList &) = delete;

      /**
       * @brief Destroy the list; the connections still in it are not closed or freed
       */
      ~ConnectionList() = default;

      /**
       * @brief Lock the list
       * @return the guard; unlock() or its end releases the list
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief A guard of the list mutex that does not lock it yet, for a region that locks later or not at all
       * @param defer std::defer_lock
       * @return the guard; its lock() takes the list
       */
      [[nodiscard]] Lock lock(std::defer_lock_t defer) const;

      /**
       * @brief Add a connection at the end and index it under its remote endpoint's key, if it has one
       *
       * Either adds the connection completely or changes nothing. On success the list references the connection
       * until it is taken out again; the caller must not free it before.
       *
       * Debug builds have a test hook for the callers' failure paths: while the fault point
       * `comm_connection_list_append` is armed, the add fails with #CL_RETVAL_MALLOC.
       *
       * @param lock the token of lock()
       * @param connection the connection, not nullptr and not in the list yet
       * @return #CL_RETVAL_OK if the connection was added; #CL_RETVAL_PARAMS for nullptr or a connection in the
       *         list already; #CL_RETVAL_ENDPOINT_NOT_UNIQUE if another connection holds the endpoint key;
       *         #CL_RETVAL_MALLOC if no memory could be had
       */
      int append(const Lock &lock, cl_com_connection_t *connection);

      /**
       * @brief Take a connection out of list and index
       *
       * Iterators to the other connections stay valid. The connection belongs to the caller again.
       *
       * @param lock the token of lock()
       * @param connection the connection
       * @return true if it was in the list
       */
      bool remove(const Lock &lock, const cl_com_connection_t *connection);

      /**
       * @brief Take the connection at an iterator out of list and index, during a walk over connections()
       * @param lock the token of lock()
       * @param position an iterator of connections() to a connection, not end()
       * @return the iterator to the connection after it
       */
      Connections::const_iterator erase(const Lock &lock, Connections::const_iterator position);

      /**
       * @brief Take every connection a predicate accepts out of list and index, in one walk
       *
       * The predicate is called once for every connection, in list order, and may change the connection's
       * state; it must not change the list and must be declared noexcept, because the connections taken out
       * before a throw would be lost. If no memory can be had for the result, nothing is taken out and the
       * predicate is not called; the caller tries again in its next round, as the old sweep skipped a
       * connection it could not set aside.
       *
       * @tparam Predicate callable as `bool(cl_com_connection_t *) noexcept`
       * @param lock the token of lock()
       * @param accept the predicate; true takes the connection out
       * @return the connections taken out, in list order, empty if none was or no memory could be had; they
       *         belong to the caller
       */
      template <typename Predicate>
      [[nodiscard]] std::vector<cl_com_connection_t *> take_if(const Lock &lock, Predicate accept);

      /**
       * @brief Index a connection of the list under its remote endpoint's key, once the key is known
       *
       * An accepted connection learns the endpoint of its peer from the connect message. An index entry under
       * another key of the same connection is dropped first.
       *
       * @param lock the token of lock()
       * @param connection the connection
       * @return true if the connection is indexed now, or there is nothing to index because its remote endpoint
       *         has no key; false if the connection is not in the list, another connection holds the key or no
       *         memory could be had
       */
      bool index(const Lock &lock, cl_com_connection_t *connection);

      /**
       * @brief Find the connection to a peer
       *
       * An endpoint with a key is looked up in the index only; an endpoint without one is compared with every
       * connection's remote endpoint along the list.
       *
       * @param lock the token of lock()
       * @param endpoint the peer; a cl_com_endpoint_t converts to a key that views its names
       * @return the connection, or nullptr
       */
      [[nodiscard]] cl_com_connection_t *find(const Lock &lock, const EndpointKey &endpoint) const;

      /**
       * @brief Whether a connection is in the list
       * @param lock the token of lock()
       * @param connection the connection; only compared, never dereferenced
       * @return true if it is
       */
      [[nodiscard]] bool contains(const Lock &lock, const cl_com_connection_t *connection) const;

      /**
       * @brief Whether a connection is in the list and was appended no later than a mark was read
       *
       * See the class description: this tells the connection seen before the mark from a connection appended
       * later at the same address.
       *
       * @param lock the token of lock()
       * @param connection the connection; only compared, never dereferenced
       * @param mark a value of mark(), read while the connection was known to be alive
       * @return true if it is the same connection and still in the list
       */
      [[nodiscard]] bool contains(const Lock &lock, const cl_com_connection_t *connection, Mark mark) const;

      /**
       * @brief The serial counter, readable without any lock
       * @return the serial drawn by the latest append
       */
      [[nodiscard]] Mark mark() const noexcept;

      /**
       * @brief Move the first connection to the end, so that the next round starts with another one
       *
       * No iterator is invalidated.
       *
       * @param lock the token of lock()
       * @return nothing
       */
      void rotate(const Lock &lock);

      /**
       * @brief The connections, in their order
       * @param lock the token of lock(); the reference is valid only while it holds the mutex
       * @return the connections
       */
      [[nodiscard]] const Connections &connections(const Lock &lock) const;

      /**
       * @brief The poll bookkeeping of ocs::comm::ConnectionPoll
       * @param lock the token of lock(); the reference may be used only while it holds the mutex
       * @return the bookkeeping
       */
      [[nodiscard]] PollState &poll_state(const Lock &lock);

      /**
       * @brief Number of connections, read without the lock
       *
       * A snapshot for statistics and logging: it may be stale by the time it is used. It needs no token, so a
       * caller may read it whether or not it holds the list (the debug message path runs both ways).
       *
       * @return the number of connections in the list at some moment during the call
       */
      [[nodiscard]] std::size_t size() const noexcept;

      /**
       * @brief Number of connections, for a caller that holds the lock
       * @param lock the token of lock()
       * @return the number of connections in the list
       */
      [[nodiscard]] std::size_t size(const Lock &lock) const;

      /**
       * @brief Whether the list is empty, for a caller that holds the lock
       * @param lock the token of lock()
       * @return true if there is no connection
       */
      [[nodiscard]] bool empty(const Lock &lock) const;
   };

   template <typename Predicate>
   std::vector<cl_com_connection_t *>
   ConnectionList::take_if(const Lock &lock, Predicate accept) {
      static_assert(std::is_nothrow_invocable_r_v<bool, Predicate &, cl_com_connection_t *>,
                    "the predicate of take_if() must be noexcept");
      check_held(lock);
      std::vector<cl_com_connection_t *> taken;
      try {
         taken.reserve(connections_.size());   // the only allocation; once it is done nothing below throws
      } catch (const std::bad_alloc &) {
         log_no_memory("take_if");
         return taken;
      }
      for (auto it = connections_.begin(); it != connections_.end();) {
         cl_com_connection_t *connection = *it;
         if (accept(connection)) {
            taken.push_back(connection);
            it = take_out(entries_.find(connection));
         } else {
            ++it;
         }
      }
      return taken;
   }

} // namespace ocs::comm
