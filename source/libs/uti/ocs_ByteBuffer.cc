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
 * @brief A growing block of bytes that owns its memory, shared by the pack buffer and commlib (CS-3262)
 */

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "uti/ocs_Alloc.h"
#include "uti/ocs_ByteBuffer.h"

namespace {
   /// The largest block a buffer asks for; larger sizes are refused without asking the C library (as max_size())
   constexpr std::size_t MAX_CAPACITY = static_cast<std::size_t>(PTRDIFF_MAX);
}

/** @brief An empty buffer with room for a number of bytes
 * @param capacity the bytes to allocate; 0 allocates nothing
 * @throw std::bad_alloc if the memory cannot be had
 */
ocs::ByteBuffer::ByteBuffer(const std::size_t capacity) {
   reserve(capacity);
}

/** @brief A buffer holding a copy of bytes
 * @param bytes the bytes; may be nullptr if @p size is 0
 * @param size how many; the capacity is exactly this
 * @return the buffer, without a block if @p size is 0
 * @throw std::bad_alloc if the memory cannot be had
 */
ocs::ByteBuffer
ocs::ByteBuffer::copy_of(const void *const bytes, const std::size_t size) {
   ByteBuffer buffer(size);
   if (size > 0) {
      std::memcpy(buffer.data_, bytes, size);
      buffer.size_ = size;
   }
   return buffer;
}

/** @brief Take over a block of C heap memory
 *
 * The bridge from code that still allocates with `malloc()`, `realloc()`, ocs::uti::c_alloc_uninit() or
 * ocs::uti::c_alloc(), e.g. a commlib message payload or a Berkeley DB record. The buffer frees the block from now on.
 *
 * @param block the block, from the C heap; nullptr gives an empty buffer without a block (a @p size is then a
 *        caller error and ignored), a block of size and capacity 0 is freed right away
 * @param size the bytes in use
 * @param capacity the bytes allocated; a value below @p size counts as @p size
 * @return the buffer
 */
ocs::ByteBuffer
ocs::ByteBuffer::adopt(char *const block, const std::size_t size, const std::size_t capacity) noexcept {
   ByteBuffer buffer;
   if (block != nullptr) {
      if (std::max(size, capacity) == 0) {
         // an empty block: a buffer without bytes holds no block, so that capacity() 0 always means none
         std::free(block);
      } else {
         buffer.data_ = block;
         buffer.size_ = size;
         buffer.capacity_ = std::max(size, capacity);
      }
   }
   return buffer;
}

/** @brief Give the block away
 *
 * The bridge to code that still frees with `free()` or ocs::uti::c_free(). Since commlib takes an ocs::ByteBuffer
 * (CS-3262) nothing in the product uses it. The buffer is empty and without a block afterwards.
 *
 * @return the block, to be freed by the caller with `free()` or ocs::uti::c_free(); nullptr if the buffer held none
 */
char *
ocs::ByteBuffer::release() noexcept {
   size_ = 0;
   capacity_ = 0;
   return std::exchange(data_, nullptr);
}

/** @brief Make sure the block holds a number of bytes, allocating exactly that many if it must grow
 *
 * Never shrinks the block; see shrink_to_fit().
 *
 * @param capacity the bytes the block is to hold at least
 * @throw std::bad_alloc if the memory cannot be had; the buffer is unchanged then
 */
void
ocs::ByteBuffer::reserve(const std::size_t capacity) {
   if (capacity > capacity_) {
      reallocate(capacity);
   }
}

/** @brief Set the number of bytes in use
 *
 * Growing allocates exactly what is needed; the bytes added have no defined value, e.g. for a receive buffer that
 * read() fills. Shrinking keeps the block.
 *
 * @param size the bytes in use from now on
 * @throw std::bad_alloc if the memory cannot be had; the buffer is unchanged then
 */
void
ocs::ByteBuffer::resize(const std::size_t size) {
   reserve(size);
   size_ = size;
}

/** @brief Reduce the block to the bytes in use
 *
 * A buffer without bytes in use frees its block. If the C library cannot move the block, the buffer stays as it
 * was; that is not an error.
 */
void
ocs::ByteBuffer::shrink_to_fit() noexcept {
   if (size_ == capacity_) {
      return;
   }
   if (size_ == 0) {
      clear();
      return;
   }
   if (auto *block = static_cast<char *>(std::realloc(data_, size_)); block != nullptr) {
      data_ = block;
      capacity_ = size_;
   }
}

/** @brief Free the block; the buffer is empty and without a block afterwards */
void
ocs::ByteBuffer::clear() noexcept {
   std::free(data_);
   data_ = nullptr;
   size_ = 0;
   capacity_ = 0;
}

/** @brief Move the bytes in use into a block of another size
 * @param capacity the new size of the block, at least size() and more than 0
 * @throw std::bad_alloc if @p capacity exceeds the largest object size or the memory cannot be had; the buffer is
 *        unchanged then
 */
void
ocs::ByteBuffer::reallocate(const std::size_t capacity) {
   if (capacity > MAX_CAPACITY) {
      throw std::bad_alloc();
   }
   auto *block = static_cast<char *>(std::realloc(data_, capacity));
   if (block == nullptr) {
      throw std::bad_alloc();
   }
   data_ = block;
   capacity_ = capacity;
}

/** @brief The out-of-line part of reserve_more(): grow so that more bytes fit, see there
 * @param n the bytes to be added; more than capacity() - size()
 * @param granule the unit the capacity is rounded up to; 0 counts as 1
 * @throw std::bad_alloc if the size overflows or the memory cannot be had; the buffer is unchanged then
 */
void
ocs::ByteBuffer::grow(const std::size_t n, const std::size_t granule) {
   const std::size_t unit = granule == 0 ? 1 : granule;
   // a size that cannot be rounded up to whole units cannot be had either
   if (unit > MAX_CAPACITY || n > MAX_CAPACITY - size_ || size_ + n > MAX_CAPACITY - (unit - 1)) {
      throw std::bad_alloc();
   }
   const auto round_up = [unit](const std::size_t bytes) { return (bytes + unit - 1) / unit * unit; };
   const std::size_t need = round_up(size_ + n);
   // capacity_ <= MAX_CAPACITY, so the sum cannot overflow; a result above MAX_CAPACITY falls back to need
   const std::size_t geometric = capacity_ + std::min(capacity_ / 2, MAX_GROWTH);
   const std::size_t wanted = geometric > MAX_CAPACITY - (unit - 1) ? need : std::max(need, round_up(geometric));
   if (wanted > need) {
      try {
         reallocate(wanted);
         return;
      } catch (const std::bad_alloc &) {
         // the geometric size cannot be had, try what is needed
      }
   }
   reallocate(need);
}
