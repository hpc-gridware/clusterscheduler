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
 * @brief A growing text buffer the stored procedures render their output into (CS-3332)
 */

#include <cerrno>
#include <cstring>
#include <new>
#include <utility>

#include <unistd.h>

#include "uti/ocs_Alloc.h"
#include "uti/ocs_OutputBuffer.h"

/** @brief An empty buffer with room for a text of a known size
 * @param capacity the size in bytes the text is expected to reach
 * @throw std::bad_alloc if the capacity would overflow; out of memory aborts the process, as in c_alloc()
 */
ocs::OutputBuffer::OutputBuffer(const std::size_t capacity) {
   ensure(capacity);
}

/** @brief Grow the block so that a text of a size and its NUL fit
 *
 * At least doubles the block, so that appending piece by piece costs amortised constant time per byte. The
 * text moves into a new block from ocs::uti::c_alloc_uninit(); the old block is freed. The block is not zeroed:
 * only the first size_ bytes are ever read, and they are copied or appended before.
 *
 * @param size the length the text is to reach
 * @throw std::bad_alloc if the size would overflow; the block and the text are unchanged then. Out of memory
 *        aborts the process, as in c_alloc_uninit().
 */
void
ocs::OutputBuffer::grow(const std::size_t size) {
   constexpr std::size_t MIN_CAPACITY = 256;
   if (size >= static_cast<std::size_t>(-1) / 2) {
      throw std::bad_alloc();
   }
   std::size_t capacity = capacity_ < MIN_CAPACITY ? MIN_CAPACITY : capacity_ * 2;
   if (capacity <= size) {
      capacity = size + 1;
   }
   ocs::uti::c_ptr<char> block{ocs::uti::c_alloc_uninit<char>(capacity)};
   if (size_ > 0) {
      std::memcpy(block.get(), data_.get(), size_);
   }
   data_ = std::move(block);
   capacity_ = capacity;
}

/** @brief Give the text away as a NUL-terminated C string, without a copy
 *
 * Made for ocs::tom::Element::adopt(), which hands the string to a field that frees it with ocs::uti::c_free(). The
 * buffer is empty afterwards and can be used again; it allocates a new block then.
 *
 * @return the text, NUL terminated, owned by the caller and to be freed with ocs::uti::c_free() or held in an
 *         ocs::uti::c_ptr; a freshly allocated "" if the buffer is empty (it keeps its block then), never nullptr.
 *         Out of memory aborts the process, as in c_alloc().
 */
char *
ocs::OutputBuffer::release() {
   if (size_ == 0) {
      // nothing to hand over: one byte for "", rather than a block of MIN_CAPACITY or more; the buffer keeps its
      // block for further appends
      return ocs::uti::c_alloc<char>(1);   // zeroed: ""
   }
   data_.get()[size_] = '\0';   // grow() always keeps room for it
   size_ = 0;
   capacity_ = 0;
   return data_.release();
}

/** @brief Write the text to a file descriptor
 *
 * Writes until all of it is written; an interrupted or partial write() is continued. The text stays in the
 * buffer.
 *
 * @param fd the file descriptor, e.g. STDOUT_FILENO
 * @return true if the whole text was written, false if write() failed; errno tells why
 */
bool
ocs::OutputBuffer::write_to(const int fd) const {
   const char *data = data_.get();
   std::size_t remaining = size_;
   while (remaining > 0) {
      const ssize_t written = write(fd, data, remaining);
      if (written < 0) {
         if (errno == EINTR) {
            continue;
         }
         return false;
      }
      data += written;
      remaining -= static_cast<std::size_t>(written);
   }
   return true;
}
