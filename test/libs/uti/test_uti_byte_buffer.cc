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
 * @brief Module test of ocs::ByteBuffer, the byte block shared by the pack buffer and commlib (CS-3262)
 */

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "uti/ocs_ByteBuffer.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"

namespace {
   constexpr std::size_t MiB = 1024 * 1024; ///< one mebibyte, the granule of a pack buffer

   /** @brief The bytes in use of a buffer as a string, for comparisons
    * @param buffer the buffer
    * @return its bytes
    */
   std::string
   bytes_of(const ocs::ByteBuffer &buffer) {
      return buffer.empty() ? std::string() : std::string(buffer.data(), buffer.size());
   }

   /** @brief Whether a call throws std::bad_alloc and leaves a buffer exactly as it was
    * @tparam F type of the call
    * @param buffer the buffer the call works on
    * @param call the call
    * @return true if std::bad_alloc came and block, size, capacity and bytes are unchanged
    */
   template<typename F>
   bool
   throws_unchanged(ocs::ByteBuffer &buffer, F call) {
      const char *block = buffer.data();
      const std::size_t size = buffer.size();
      const std::size_t capacity = buffer.capacity();
      const std::string bytes = bytes_of(buffer);
      bool thrown = false;
      try {
         call();
      } catch (const std::bad_alloc &) {
         thrown = true;
      }
      return thrown && buffer.data() == block && buffer.size() == size && buffer.capacity() == capacity &&
             bytes_of(buffer) == bytes;
   }
} // namespace

/**
 * @brief An empty buffer holds no block, and every operation on it is harmless
 *
 * @return nothing; CHECK records the results
 */
static void
test_empty() {
   ocs::ByteBuffer empty;
   CHECK(1, "a new buffer is empty and holds no block",
         empty.empty() && empty.size() == 0 && empty.capacity() == 0 && empty.data() == nullptr);
   empty.shrink_to_fit();
   empty.clear();
   empty.append(nullptr, 0);
   empty.reserve(0);
   CHECK(2, "shrink_to_fit(), clear(), an empty append() and reserve(0) allocate nothing",
         empty.data() == nullptr && empty.capacity() == 0);
   CHECK(3, "release() of an empty buffer gives nullptr", empty.release() == nullptr);

   const ocs::ByteBuffer none = ocs::ByteBuffer::copy_of(nullptr, 0);
   const ocs::ByteBuffer zero(0);
   CHECK(4, "copy_of() nothing and a capacity of 0 hold no block",
         none.data() == nullptr && none.capacity() == 0 && zero.data() == nullptr && zero.capacity() == 0);

   CHECK(5, "the type is move-only",
         !std::is_copy_constructible_v<ocs::ByteBuffer> && !std::is_copy_assignable_v<ocs::ByteBuffer> &&
         std::is_nothrow_move_constructible_v<ocs::ByteBuffer> && std::is_nothrow_move_assignable_v<ocs::ByteBuffer>);
}

/**
 * @brief append() keeps the bytes in order and grows geometrically, also from the buffer's own bytes
 *
 * @return nothing; CHECK records the results
 */
static void
test_append() {
   ocs::ByteBuffer buffer;
   buffer.append("abc", 3);
   buffer.append("", 0);
   buffer.append("defg", 4);
   CHECK(10, "appended bytes come out in order", bytes_of(buffer) == "abcdefg" && buffer.size() == 7);

   ocs::ByteBuffer counted;
   std::size_t moves = 0;
   std::size_t capacity = counted.capacity();
   bool content_ok = true;
   for (std::size_t i = 0; i < 1000000; ++i) {
      const auto byte = static_cast<char>('a' + i % 26);
      counted.append(&byte, 1);
      if (counted.capacity() != capacity) {
         capacity = counted.capacity();
         ++moves;
      }
   }
   for (std::size_t i = 0; i < counted.size(); i += 997) {
      content_ok = content_ok && counted.data()[i] == static_cast<char>('a' + i % 26);
   }
   CHECK(11, "one million single byte appends grow the block fewer than 50 times (geometric growth)",
         counted.size() == 1000000 && moves < 50 && content_ok);

   // a part of the buffer's own bytes appended to it, also when that moves the block
   ocs::ByteBuffer self;
   self.append("abc", 3);
   for (int i = 0; i < 10; ++i) {
      self.append(self.data(), self.size());
   }
   self.append(self.data() + 1, 2);
   const std::string text = bytes_of(self);
   CHECK(12, "appending the buffer's own bytes, while the block grows and moves, appends a copy of them",
         text.size() == 3 * 1024 + 2 && text.substr(0, 6) == "abcabc" && text.substr(3 * 1024) == "bc");
}

/**
 * @brief reserve(), reserve_more() with a granule and resize() size the block as documented
 *
 * @return nothing; CHECK records the results
 */
static void
test_reserve() {
   ocs::ByteBuffer exact;
   exact.reserve(100);
   const char *block = exact.data();
   exact.append(std::string(100, 'x').data(), 100);
   CHECK(20, "reserve() allocates exactly, appending within it keeps the block",
         exact.capacity() == 100 && exact.data() == block && exact.size() == 100);
   exact.reserve(10);
   CHECK(21, "reserve() below the capacity does not shrink", exact.capacity() == 100 && exact.data() == block);

   // the growth policy of the pack buffer: by half, at least what is needed, in whole MiB
   ocs::ByteBuffer pack;
   pack.reserve_more(1, MiB);
   const std::size_t first = pack.capacity();
   pack.resize(MiB);
   pack.reserve_more(1, MiB);
   const std::size_t second = pack.capacity();
   pack.resize(second);
   pack.reserve_more(1, MiB);
   const std::size_t third = pack.capacity();
   pack.resize(third);
   pack.reserve_more(1, MiB);
   const std::size_t fourth = pack.capacity();
   CHECK(22, "with a granule of 1 MiB the capacity goes 1, 2, 3, 5 MiB",
         first == MiB && second == 2 * MiB && third == 3 * MiB && fourth == 5 * MiB);
   pack.reserve_more(fourth - pack.size(), MiB);
   CHECK(23, "reserve_more() of what already fits does not grow", pack.capacity() == fourth);
   pack.reserve_more(10 * MiB + 1, 0);
   CHECK(24, "a granule of 0 counts as 1, and a need above the geometric size gets exactly the need",
         pack.capacity() == pack.size() + 10 * MiB + 1);

   // above 128 MiB the growth is capped: 129 MiB grow to 193 MiB, not to 129 + 64.5 rounded up = 194 MiB
   ocs::ByteBuffer large(129 * MiB);
   large.resize(129 * MiB);
   large.reserve_more(1, MiB);
   CHECK(27, "a buffer above 128 MiB grows by MAX_GROWTH (64 MiB), not by half its size",
         ocs::ByteBuffer::MAX_GROWTH == 64 * MiB && large.capacity() == 193 * MiB);
   large.clear();

   ocs::ByteBuffer sized;
   sized.append("0123456789", 10);
   sized.resize(4);
   const std::size_t kept = sized.capacity();
   CHECK(25, "resize() down keeps the block and the leading bytes", bytes_of(sized) == "0123" && kept >= 10);
   sized.resize(kept + 6);
   CHECK(26, "resize() up keeps the leading bytes and allocates exactly",
         sized.size() == kept + 6 && sized.capacity() == kept + 6 && std::string_view(sized.data(), 4) == "0123");
}

/**
 * @brief Sizes that overflow or exceed the largest object throw std::bad_alloc and change nothing
 *
 * None of these sizes reaches the C library, so the test also runs under ASAN without
 * allocator_may_return_null.
 *
 * @return nothing; CHECK records the results
 */
static void
test_overflow() {
   ocs::ByteBuffer buffer;
   buffer.append("abc", 3);
   CHECK(30, "reserve_more() of SIZE_MAX bytes throws and changes nothing",
         throws_unchanged(buffer, [&buffer] { buffer.reserve_more(SIZE_MAX); }));
   CHECK(31, "reserve_more() whose rounding to the granule exceeds the largest object throws and changes nothing",
         throws_unchanged(buffer, [&buffer] { buffer.reserve_more(SIZE_MAX / 2 - 13, MiB); }));
   CHECK(32, "a granule above the largest object throws and changes nothing",
         throws_unchanged(buffer, [&buffer] { buffer.reserve_more(100, SIZE_MAX); }));
   CHECK(33, "reserve() and resize() above the largest object throw and change nothing",
         throws_unchanged(buffer, [&buffer] { buffer.reserve(static_cast<std::size_t>(PTRDIFF_MAX) + 1); }) &&
         throws_unchanged(buffer, [&buffer] { buffer.resize(SIZE_MAX); }));
   CHECK(34, "append() of more bytes than fit into an object throws and changes nothing",
         throws_unchanged(buffer, [&buffer] { buffer.append(buffer.data(), SIZE_MAX - 1); }));
}

/**
 * @brief Moves, adopt(), release() and copy_of() pass the block on without a copy and without a leak
 *
 * @return nothing; CHECK records the results
 */
static void
test_ownership() {
   ocs::ByteBuffer source;
   source.append("payload", 7);
   const char *block = source.data();
   ocs::ByteBuffer moved(std::move(source));
   CHECK(40, "move construction takes the block, the source is empty without a block",
         moved.data() == block && bytes_of(moved) == "payload" && source.data() == nullptr && source.size() == 0 &&
         source.capacity() == 0);

   ocs::ByteBuffer target;
   target.append("old", 3);
   target = std::move(moved);
   CHECK(41, "move assignment frees the own block and takes the other one",
         target.data() == block && bytes_of(target) == "payload" && moved.data() == nullptr);
   auto &alias = target;
   target = std::move(alias);
   CHECK(42, "self move assignment keeps the block", target.data() == block && bytes_of(target) == "payload");

   // a block from the C heap, as commlib or Berkeley DB deliver it
   char *c_block = ocs::uti::c_alloc<char>(16);
   std::memcpy(c_block, "received", 8);
   ocs::ByteBuffer adopted = ocs::ByteBuffer::adopt(c_block, 8, 16);
   CHECK(43, "adopt() takes the block as it is", adopted.data() == c_block && adopted.size() == 8 &&
                                                 adopted.capacity() == 16 && bytes_of(adopted) == "received");
   adopted.append("!", 1);
   const ocs::ByteBuffer from_null = ocs::ByteBuffer::adopt(nullptr, 5, 5);
   const ocs::ByteBuffer below = ocs::ByteBuffer::adopt(ocs::uti::c_alloc<char>(4), 4, 1);
   const ocs::ByteBuffer zero = ocs::ByteBuffer::adopt(ocs::uti::c_alloc<char>(1), 0, 0);
   CHECK(44, "adopt() of nullptr and of an empty block is empty without a block, a capacity below the size counts",
         from_null.data() == nullptr && from_null.size() == 0 && below.capacity() == 4 && zero.data() == nullptr &&
         zero.capacity() == 0);

   const char *adopted_block = adopted.data();
   const ocs::uti::c_ptr<char> released{adopted.release()};
   CHECK(45, "release() hands the block over and leaves the buffer empty without a block",
         released.get() == adopted_block && std::string_view(released.get(), 9) == "received!" &&
         adopted.data() == nullptr && adopted.size() == 0 && adopted.capacity() == 0);

   const char original[] = "copy";
   const ocs::ByteBuffer copy = ocs::ByteBuffer::copy_of(original, 4);
   CHECK(46, "copy_of() holds its own block of exactly the size",
         copy.data() != original && bytes_of(copy) == "copy" && copy.capacity() == 4);
}

/**
 * @brief shrink_to_fit() and clear() give memory back
 *
 * @return nothing; CHECK records the results
 */
static void
test_shrink() {
   ocs::ByteBuffer buffer;
   buffer.reserve_more(100, MiB);
   buffer.append("kept", 4);
   buffer.shrink_to_fit();
   CHECK(50, "shrink_to_fit() reduces the block to the bytes in use and keeps them",
         buffer.capacity() == 4 && bytes_of(buffer) == "kept");
   buffer.resize(0);
   buffer.shrink_to_fit();
   CHECK(51, "shrink_to_fit() of a buffer without bytes in use frees the block",
         buffer.data() == nullptr && buffer.capacity() == 0);
   buffer.append("again", 5);
   buffer.clear();
   CHECK(52, "clear() frees the block", buffer.data() == nullptr && buffer.size() == 0 && buffer.capacity() == 0);
   buffer.append("reused", 6);
   CHECK(53, "a cleared buffer can be used again", bytes_of(buffer) == "reused");
}

int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"BYTEBUF-01", "empty",
       "an empty buffer holds no block, and operations that need no memory allocate none",
       {"create an empty buffer", "shrink, clear, append nothing, reserve 0, release",
        "copy nothing, construct with capacity 0", "check the copy and move traits"},
       "no block, release() gives nullptr, the type is move-only",
       {}, {1, 2, 3, 4, 5}, test_empty},
      {"BYTEBUF-02", "append",
       "append() keeps the bytes in order and grows geometrically, also from the buffer's own bytes",
       {"append three pieces", "append one byte a million times and count the moves of the block",
        "append the buffer's own bytes ten times and a part of them"},
       "the bytes are the concatenation; fewer than 50 moves; the self appends are copies",
       {}, {10, 11, 12}, test_append},
      {"BYTEBUF-03", "reserve",
       "reserve(), reserve_more() with a granule and resize() size the block as documented",
       {"reserve exactly and append within it", "grow with a granule of 1 MiB four times",
        "reserve what fits and more than the geometric size", "grow a 129 MiB buffer by one byte",
        "resize down and up"},
       "exact sizes, the pack buffer sequence 1, 2, 3, 5 MiB, the cap of 64 MiB, leading bytes kept; the fallback to "
       "the size needed when the geometric size cannot be had is not reached without fault injection",
       {}, {20, 21, 22, 23, 24, 25, 26, 27}, test_reserve},
      {"BYTEBUF-04", "overflow",
       "sizes that overflow or exceed the largest object throw std::bad_alloc and change nothing",
       {"reserve_more SIZE_MAX", "reserve_more with an overflowing rounding", "use a huge granule",
        "reserve and resize beyond PTRDIFF_MAX", "append nearly SIZE_MAX bytes"},
       "std::bad_alloc each time; block, size, capacity and bytes unchanged",
       {}, {30, 31, 32, 33, 34}, test_overflow},
      {"BYTEBUF-05", "ownership",
       "moves, adopt(), release() and copy_of() pass the block on without a copy and without a leak",
       {"move construct and move assign, also onto itself", "adopt a C heap block and append to it",
        "adopt nullptr, an empty block and a capacity below the size", "release the block into a c_ptr", "copy bytes"},
       "the block changes owner, the source is empty; release() gives the block itself",
       {}, {40, 41, 42, 43, 44, 45, 46}, test_ownership},
      {"BYTEBUF-06", "shrink, clear",
       "shrink_to_fit() and clear() give memory back, and the buffer stays usable",
       {"shrink a 1 MiB block holding 4 bytes", "shrink an empty one", "clear and reuse"},
       "capacity equals size, no block when empty, reuse works",
       {}, {50, 51, 52, 53}, test_shrink},
   });
}
