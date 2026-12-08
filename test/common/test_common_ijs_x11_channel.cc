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

/*
 * The X11 messages of the interactive job support carry a channel header: the connection id and the generation of
 * the channel (CS-3406). Shepherd and qrsh client write it with ocs_ijs_x11_put_channel() and read it with
 * ocs_ijs_x11_get_channel(); a message whose generation is not the one of the channel is dropped. These tests pin the
 * wire layout, both directions of the conversion, and the refusal of data too short for a header.
 */

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "sge_ijs_comm.h"

static int failures = 0;

/**
 * @brief Count and print the outcome of one check
 *
 * @param ok   whether the check passed
 * @param what what was checked
 */
static void
check(const bool ok, const char *what) {
   printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
   if (!ok) {
      failures++;
   }
}

/** @brief The header is four bytes: connection id and generation, both big-endian */
static void
test_wire_layout() {
   char buf[X11_CHANNEL_HEADER_SIZE];
   ocs_ijs_x11_put_channel(buf, 0x0102, 0xA0B0);
   const auto *b = reinterpret_cast<const unsigned char *>(buf);
   check(X11_CHANNEL_HEADER_SIZE == 4, "the channel header has four bytes");
   check(b[0] == 0x01 && b[1] == 0x02, "the connection id comes first, big-endian");
   check(b[2] == 0xA0 && b[3] == 0xB0, "the generation follows, big-endian");
}

/** @brief Every connection id and generation survive the way through the header */
static void
test_round_trip() {
   bool all = true;
   for (int conn_id = 0; conn_id < 64; conn_id++) {
      for (const std::uint16_t generation : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{0x7FFF},
                                             std::uint16_t{0x8000}, std::uint16_t{0xFFFF}}) {
         char buf[X11_CHANNEL_HEADER_SIZE + 3] = {};
         ocs_ijs_x11_put_channel(buf, conn_id, generation);
         memcpy(buf + X11_CHANNEL_HEADER_SIZE, "abc", 3);
         int read_conn_id = -1;
         std::uint16_t read_generation = 0;
         std::size_t payload_len = 0;
         if (!ocs_ijs_x11_get_channel(buf, sizeof(buf), &read_conn_id, &read_generation, &payload_len)
             || read_conn_id != conn_id || read_generation != generation || payload_len != 3) {
            printf("FAIL  conn_id %d generation %d came back as %d, %d with %zu payload bytes\n", conn_id,
                   generation, read_conn_id, read_generation, payload_len);
            all = false;
         }
      }
   }
   check(all, "connection id, generation and payload length survive the round trip");
}

/** @brief Data shorter than the header is refused, a header without payload is accepted */
static void
test_short_data() {
   char buf[X11_CHANNEL_HEADER_SIZE] = {};
   int conn_id;
   std::uint16_t generation;
   std::size_t payload_len = 99;
   bool refused = true;
   for (std::size_t len = 0; len < X11_CHANNEL_HEADER_SIZE; len++) {
      refused = refused && !ocs_ijs_x11_get_channel(buf, len, &conn_id, &generation, &payload_len);
   }
   check(refused, "data shorter than the header is refused");
   check(!ocs_ijs_x11_get_channel(nullptr, 8, &conn_id, &generation, &payload_len), "no data is refused");
   check(ocs_ijs_x11_get_channel(buf, sizeof(buf), &conn_id, &generation, &payload_len) && payload_len == 0,
         "a header without payload is accepted, with no payload");
}

/**
 * @brief Run the tests
 * @return 0 if all checks passed, 1 otherwise
 */
int
main() {
   test_wire_layout();
   test_round_trip();
   test_short_data();
   printf("%s\n", failures == 0 ? "all checks passed" : "checks failed");
   return failures == 0 ? 0 : 1;
}
