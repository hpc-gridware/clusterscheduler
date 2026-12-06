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
 * @brief A growing block of bytes that owns its memory, shared by the pack buffer and commlib (CS-3262)
 *
 * Message payloads and pack buffers used to be raw C blocks whose ownership was passed by hand: commlib freed what
 * the pack buffer had grown with `realloc()`, and the pack buffer adopted what commlib had received. Both sides
 * therefore had to use the same allocator without either of them saying so. ocs::ByteBuffer makes the block an
 * object with one owner at a time; a hand-over is a move.
 *
 * @code
 * ocs::ByteBuffer bytes;
 * bytes.append(header, header_size);                 // grows geometrically
 * bytes.reserve_more(n, CHUNK);                      // the growth policy of the pack buffer
 * ocs::ByteBuffer sent = std::move(bytes);           // the new owner frees it
 * @endcode
 *
 * The memory is C heap memory (`malloc()`, `realloc()`, `free()`), used only inside this type: `realloc()` lets a
 * large block grow without a copy where the C library can (glibc moves mmapped blocks with `mremap()`), and during
 * the transition adopt() and release() exchange blocks with code that still frees them with sge_free().
 *
 * Out of memory throws `std::bad_alloc` and leaves the buffer as it was. Unlike ocs::uti::c_alloc() nothing aborts
 * here: the caller decides, e.g. the pack code reports PACK_ENOMEM. commlib does not catch it yet, so a payload that
 * cannot be had terminates the process as sge_malloc() did; refusing such a message is a later step of CS-3262.
 */

#include <cstddef>
#include <cstring>
#include <functional>
#include <utility>

namespace ocs {
   /** @brief An owned, growing block of bytes
    *
    * Move-only; not thread safe. The bytes between size() and capacity() are allocated but have no defined value.
    * An empty buffer may hold no block at all: data() is nullptr then.
    */
   class ByteBuffer {
   public:
      /// The most reserve_more() grows a buffer by beyond what is needed, so that a large buffer wastes at most this
      static constexpr std::size_t MAX_GROWTH = 64 * static_cast<std::size_t>(1024 * 1024);

   private:
      char *data_ = nullptr;     ///< The block, from the C heap; nullptr while nothing is allocated
      std::size_t size_ = 0;     ///< Bytes in use
      std::size_t capacity_ = 0; ///< Bytes allocated

      void
      reallocate(std::size_t capacity);

      void
      grow(std::size_t n, std::size_t granule);

   public:
      /** @brief An empty buffer without a block */
      ByteBuffer() noexcept = default;

      explicit ByteBuffer(std::size_t capacity);

      ByteBuffer(const ByteBuffer &) = delete;
      ByteBuffer &operator=(const ByteBuffer &) = delete;

      /** @brief Take over the block of another buffer
       * @param other the buffer, empty and without a block afterwards
       */
      ByteBuffer(ByteBuffer &&other) noexcept
         : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)),
           capacity_(std::exchange(other.capacity_, 0)) {
      }

      /** @brief Free the own block and take over the one of another buffer
       * @param other the buffer, empty and without a block afterwards
       * @return this buffer
       */
      ByteBuffer &
      operator=(ByteBuffer &&other) noexcept {
         if (this != &other) {
            clear();
            data_ = std::exchange(other.data_, nullptr);
            size_ = std::exchange(other.size_, 0);
            capacity_ = std::exchange(other.capacity_, 0);
         }
         return *this;
      }

      /** @brief Free the block */
      ~ByteBuffer() {
         clear();
      }

      [[nodiscard]] static ByteBuffer
      copy_of(const void *bytes, std::size_t size);

      [[nodiscard]] static ByteBuffer
      adopt(char *block, std::size_t size, std::size_t capacity) noexcept;

      [[nodiscard]] char *
      release() noexcept;

      /** @brief The first byte
       * @return the block, nullptr if the buffer holds none
       */
      [[nodiscard]] char *
      data() noexcept {
         return data_;
      }

      /** @brief The first byte, for reading
       * @return the block, nullptr if the buffer holds none
       */
      [[nodiscard]] const char *
      data() const noexcept {
         return data_;
      }

      /** @brief The bytes in use
       * @return their number
       */
      [[nodiscard]] std::size_t
      size() const noexcept {
         return size_;
      }

      /** @brief The bytes allocated
       * @return their number, at least size()
       */
      [[nodiscard]] std::size_t
      capacity() const noexcept {
         return capacity_;
      }

      /** @brief Whether no byte is in use
       * @return true if size() is 0
       */
      [[nodiscard]] bool
      empty() const noexcept {
         return size_ == 0;
      }

      void
      reserve(std::size_t capacity);

      /** @brief Make room for more bytes behind size(), growing geometrically
       *
       * Does nothing if they fit. Otherwise the block grows by half its capacity, by at most #MAX_GROWTH, and at
       * least to what is needed; both rounded up to a whole multiple of @p granule. If the geometric size cannot be
       * had, the size needed is tried. Appending piece by piece costs amortised constant time per byte.
       *
       * @param n the bytes to be added
       * @param granule the unit the capacity is rounded up to, e.g. 1 MiB for a pack buffer; 0 counts as 1
       * @throw std::bad_alloc if the size overflows or the memory cannot be had; the buffer is unchanged then
       */
      void
      reserve_more(const std::size_t n, const std::size_t granule = 1) {
         if (n > capacity_ - size_) [[unlikely]] {
            grow(n, granule);
         }
      }

      void
      resize(std::size_t size);

      /** @brief Append bytes, growing geometrically
       *
       * The bytes may be a part of this buffer's own block, also of the room behind size(): they are located by
       * their offset, which stays valid when the block moves.
       *
       * @param bytes the bytes; may be nullptr if @p n is 0
       * @param n how many
       * @throw std::bad_alloc if the size overflows or the memory cannot be had; the buffer is unchanged then
       */
      void
      append(const void *bytes, const std::size_t n) {
         if (n == 0) {
            return;
         }
         const auto *source = static_cast<const char *>(bytes);
         if (n > capacity_ - size_) [[unlikely]] {
            // the whole block, not only the bytes in use: a source in the spare room moves with it as well
            if (data_ != nullptr && std::less_equal<>()(data_, source) && std::less<>()(source, data_ + capacity_)) {
               const auto offset = static_cast<std::size_t>(source - data_);
               grow(n, 1);
               source = data_ + offset;
            } else {
               grow(n, 1);
            }
         }
         std::memmove(data_ + size_, source, n);
         size_ += n;
      }

      void
      shrink_to_fit() noexcept;

      void
      clear() noexcept;
   };
} // namespace ocs
