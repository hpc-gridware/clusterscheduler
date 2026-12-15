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
 * @brief Unit tests for reading the qrsh socket message (CS-3555)
 *
 * The message qlogin_starter and the shepherd send to qrsh is read up to its null byte into a string. It has an
 * upper bound: a longer message is refused instead of growing qrsh's memory, the socket is closed on every path.
 * The peer is the other end of a socketpair, fed by a thread, so a message larger than the socket buffer works.
 */

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "uti/ocs_strerror.h"
#include "uti/sge_component.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_qsh_socket.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

/**
 * @brief Result of one read through a socketpair
 */
struct ReadResult {
   bool ok{false};             ///< what read_qrsh_socket_message() returned
   std::string message;        ///< the message it read
   bool closed{false};         ///< whether it closed its end of the socketpair
};

/**
 * @brief Send data from a peer thread and read it with read_qrsh_socket_message()
 *
 * The peer writes all of data (until the reader closes its end) and closes its own end afterward, so a missing
 * null byte ends in end-of-file instead of blocking the test.
 *
 * @param data the bytes the peer sends, a null byte included if the message is to be complete
 * @param max_length the bound passed to read_qrsh_socket_message()
 *
 * @return the return value, the message read and whether the reader's descriptor was closed
 */
static ReadResult
read_through_socketpair(const std::string &data, const size_t max_length) {
   ReadResult result;
   int fds[2];
   if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
      printf("socketpair() failed: %s\n", ocs_strerror(errno));
      return result;
   }

   // the peer: write everything, stop when the reader has gone away (EPIPE, SIGPIPE is ignored)
   std::thread peer([&data, fd = fds[1]] {
      size_t written = 0;
      while (written < data.size()) {
         const ssize_t n = write(fd, data.data() + written, data.size() - written);
         if (n <= 0) {
            break;
         }
         written += static_cast<size_t>(n);
      }
      close(fd);
   });

   result.ok = ocs::qsh::read_qrsh_socket_message(fds[0], result.message, max_length);
   result.closed = fcntl(fds[0], F_GETFD) == -1 && errno == EBADF;
   peer.join();
   if (!result.closed) {
      close(fds[0]);
   }
   return result;
}

/**
 * @brief Well-formed messages, as qlogin_starter and the shepherd send them, are read in full
 */
static void
test_well_formed() {
   printf("\n--- well-formed messages ---\n");

   // T01: the qlogin_starter context
   const std::string context = "0:40123:/opt/ocs/utilbin/lx-amd64:/home/user/work:node01.example.com";
   auto r = read_through_socketpair(context + '\0', ocs::qsh::QRSH_SOCKET_MESSAGE_MAX);
   CHECK(1, "context message is read", r.ok && r.message == context);
   CHECK(2, "socket is closed after a message", r.closed);

   // T03: an exit code with an error text
   r = read_through_socketpair(std::string("1:cannot start job\0", 19), ocs::qsh::QRSH_SOCKET_MESSAGE_MAX);
   CHECK(3, "exit code message is read", r.ok && r.message == "1:cannot start job");

   // T04: the empty message is read (the callers refuse it themselves)
   r = read_through_socketpair(std::string(1, '\0'), ocs::qsh::QRSH_SOCKET_MESSAGE_MAX);
   CHECK(4, "empty message is read", r.ok && r.message.empty());
}

/**
 * @brief A connection closed before the null byte is an error, and the socket is closed then, too
 */
static void
test_end_of_file() {
   printf("\n--- end of file before the null byte ---\n");

   // T05: no null byte
   const auto r = read_through_socketpair("0:40123:/opt/ocs", ocs::qsh::QRSH_SOCKET_MESSAGE_MAX);
   CHECK(5, "end of file before the null byte is refused", !r.ok);
   CHECK(6, "socket is closed after an error", r.closed);
}

/**
 * @brief The upper bound: a message of max_length bytes is read, one byte more is refused
 */
static void
test_upper_bound() {
   printf("\n--- upper bound ---\n");

   // T07, T08: a small bound passed explicitly
   auto r = read_through_socketpair(std::string("12345678\0", 9), 8);
   CHECK(7, "message of exactly max_length is read", r.ok && r.message == "12345678");
   r = read_through_socketpair(std::string("123456789\0", 10), 8);
   CHECK(8, "message one byte over max_length is refused", !r.ok);
   CHECK(9, "socket is closed after a refused message", r.closed);

   // T10, T11: the default bound, more than any socket buffer
   const size_t max = ocs::qsh::QRSH_SOCKET_MESSAGE_MAX;
   r = read_through_socketpair(std::string(max, 'x') + '\0', max);
   CHECK(10, "message of QRSH_SOCKET_MESSAGE_MAX bytes is read", r.ok && r.message.size() == max);
   r = read_through_socketpair(std::string(max + 1, 'x') + '\0', max);
   CHECK(11, "message of QRSH_SOCKET_MESSAGE_MAX + 1 bytes is refused", !r.ok);

   // T12: a peer streaming far past the bound without a null byte is cut off at the bound
   r = read_through_socketpair(std::string(16 * max, 'x'), max);
   CHECK(12, "stream without null byte is refused at the bound", !r.ok && r.message.size() <= max + 1);
}

static std::atomic<int> s_signals_caught{0};

/**
 * @brief Count a signal; installed without SA_RESTART, like qrsh's handlers of SIGINT, SIGQUIT and SIGTERM
 * @param sig the signal number (unused)
 */
static void
count_signal([[maybe_unused]] const int sig) {
   ++s_signals_caught;
}

/**
 * @brief A signal that interrupts the blocked read does not cost the message
 *
 * qrsh installs its handlers of SIGINT, SIGQUIT and SIGTERM without SA_RESTART, so a signal forwarded while
 * get_remote_exit_code() waits for the exit code interrupts read() with EINTR. The read has to go on then, or
 * qrsh loses the remote exit code. The peer interrupts the reader twice before it sends the message.
 */
static void
test_interrupted_read() {
   printf("\n--- read interrupted by a signal ---\n");

   struct sigaction sa{};
   sa.sa_handler = count_signal;
   sigemptyset(&sa.sa_mask);
   sa.sa_flags = 0; // no SA_RESTART
   struct sigaction old_sa{};
   sigaction(SIGUSR1, &sa, &old_sa);

   int fds[2];
   if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
      printf("socketpair() failed: %s\n", ocs_strerror(errno));
      ++s_fail;
      return;
   }

   // the peer: interrupt the reader blocked in read() twice, then send the exit code message
   const pthread_t reader = pthread_self();
   s_signals_caught = 0;
   const std::string message = "0:exit code after a signal";
   std::thread peer([reader, &message, fd = fds[1]] {
      for (int i = 0; i < 2; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(200));
         pthread_kill(reader, SIGUSR1);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      [[maybe_unused]] const ssize_t n = write(fd, message.c_str(), message.size() + 1);
      close(fd);
   });

   std::string read_message;
   const bool ok = ocs::qsh::read_qrsh_socket_message(fds[0], read_message);
   peer.join();
   sigaction(SIGUSR1, &old_sa, nullptr);

   // T13: the signals did reach the reader, else the test proves nothing
   CHECK(13, "signals were delivered to the reading thread", s_signals_caught == 2);
   // T14: the message is read in full despite the EINTR
   CHECK(14, "message is read in full after EINTR", ok && read_message == message);
}

/**
 * @brief Run the checks of this module test
 * @return 0 if every check passed, 1 otherwise
 */
int main() {
   DENTER_MAIN(TOP_LAYER, "test_clients_qrsh_socket");

   // the reader closes its end while the peer may still write
   signal(SIGPIPE, SIG_IGN);
   // the refusals log ERROR, keep them off stderr
   component_set_daemonized(true);

   test_well_formed();
   test_end_of_file();
   test_upper_bound();
   test_interrupted_read();

   printf("\n%s: %d failure(s)\n", s_fail == 0 ? "PASSED" : "FAILED", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
