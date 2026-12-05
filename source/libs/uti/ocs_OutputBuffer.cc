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
#include <ostream>
#include <streambuf>

#include <unistd.h>

#include "uti/ocs_OutputBuffer.h"

/** @brief The `std::ostream` of OutputBuffer::stream(), for the views that are not converted yet
 *
 * Its stream buffer has no put area: every character the stream writes is appended to the text at once, so
 * what goes through the stream and what goes through the buffer directly stays in order. The stream keeps its
 * formatting state from one call of stream() to the next, as the stream a view got passed did.
 */
class ocs::OutputBuffer::Stream final : public std::streambuf {
   std::string &text_; ///< The text of the buffer the stream belongs to
   std::ostream os_;   ///< The stream writing through this stream buffer

public:
   /** @brief Bind the stream to the text of a buffer
    * @param text the text; must outlive the stream
    */
   explicit Stream(std::string &text) : text_(text), os_(this) {
   }

   /** @brief The stream
    * @return the stream, valid as long as this object
    */
   std::ostream &
   get() noexcept {
      return os_;
   }

protected:
   /** @brief Append one character; called for every character, since there is no put area
    * @param ch the character, or EOF for none
    * @return a value other than EOF: appending does not fail other than by throwing
    */
   int_type
   overflow(const int_type ch) override {
      if (!traits_type::eq_int_type(ch, traits_type::eof())) {
         text_.push_back(traits_type::to_char_type(ch));
      }
      return traits_type::not_eof(ch);
   }

   /** @brief Append a sequence of characters
    * @param s the characters
    * @param count how many
    * @return @p count
    */
   std::streamsize
   xsputn(const char_type *s, const std::streamsize count) override {
      text_.append(s, static_cast<std::size_t>(count));
      return count;
   }
};

/** @brief An empty buffer */
ocs::OutputBuffer::OutputBuffer() = default;

/** @brief An empty buffer with room for a text of a known size
 * @param capacity the size in bytes the text is expected to reach
 */
ocs::OutputBuffer::OutputBuffer(const std::size_t capacity) {
   text_.reserve(capacity);
}

/** @brief Free the text and the stream of stream() */
ocs::OutputBuffer::~OutputBuffer() = default;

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
   const char *data = text_.data();
   std::size_t remaining = text_.size();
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

/** @brief A stream that appends to this buffer, for a view that still writes to a `std::ostream`
 *
 * Created on the first call and the same stream on every further call, with the formatting state it was left
 * in. What is written to it is in the text at once, in order with what is appended directly. Transitional: it
 * goes away when every view is converted.
 *
 * @return the stream, valid as long as the buffer
 */
std::ostream &
ocs::OutputBuffer::stream() {
   if (stream_ == nullptr) {
      stream_ = std::make_unique<Stream>(text_);
   }
   return stream_->get();
}
