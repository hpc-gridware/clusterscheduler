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
 * @brief A growing text buffer the stored procedures render their output into (CS-3332)
 *
 * The views of the stored procedures wrote their output piece by piece into a `std::ostream`. Every `<<` there
 * pays for a sentry, virtual calls into the stream buffer, the locale of the stream for numbers and the
 * formatting state of the stream; an `std::ostringstream` copies the whole text once more when it is read.
 * ocs::OutputBuffer appends to one block of memory instead:
 *
 * @code
 * ocs::OutputBuffer out;
 * out.format("{:<{}} {}\n", ocs::ascii_width("job_number:"), left_width, job_id);
 * out.indent(level).append("\"name\": ").append(name);
 * element.adopt<ST_name>(out.release());   // the field takes the text over, no copy
 * @endcode
 *
 * The block is C memory from ocs::uti::c_alloc_uninit(), so that release() can hand it to a field of the object
 * model, which frees its strings with ocs::uti::c_free() (CS-3332 3.1). A `std::string` cannot give its memory away.
 *
 * Numbers go through std::format, which does not depend on a locale (no `L` in a spec). That is what the views
 * printed before: no stream of a procedure was imbued and no program sets the global C++ locale.
 */

#include <cstddef>
#include <cstring>
#include <format>
#include <functional>
#include <string_view>
#include <type_traits>

#include "uti/ocs_Alloc.h"

namespace ocs {
   /** @brief Text buffer of a stored procedure's output
    *
    * Not copyable and not movable; one buffer belongs to one rendering. Not thread safe.
    *
    * The text lives in one block from ocs::uti::c_alloc_uninit() with room for a terminating NUL, which release()
    * writes. A length that would overflow throws std::bad_alloc and leaves the text as it was; running out of memory
    * aborts the process, as c_alloc_uninit() does.
    */
   class OutputBuffer {
   public:
      static constexpr std::size_t INDENT_WIDTH = 3;   ///< Spaces per level of indent(), as the JSON views indent
      static constexpr std::size_t FORMAT_CHUNK = 256; ///< Text format() formats on the stack before appending

   private:
      ocs::uti::c_ptr<char> data_; ///< The text, not NUL terminated; empty until something is appended
      std::size_t size_ = 0;     ///< The length of the text
      std::size_t capacity_ = 0; ///< The size of the block, one more than the longest text it holds

      void
      grow(std::size_t size);

      /** @brief Make room for a text of a size, keeping one byte for the NUL release() writes
       * @param size the length the text is to reach
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      void
      ensure(const std::size_t size) {
         if (size >= capacity_) [[unlikely]] {
            grow(size);
         }
      }

   public:
      OutputBuffer() = default;
      explicit OutputBuffer(std::size_t capacity);

      OutputBuffer(const OutputBuffer &) = delete;
      OutputBuffer &operator=(const OutputBuffer &) = delete;
      OutputBuffer(OutputBuffer &&) = delete;
      OutputBuffer &operator=(OutputBuffer &&) = delete;

      /** @brief Append a text
       *
       * The text may be a part of this buffer's own text, e.g. from view(): it is located by its offset, which
       * stays valid when the block moves.
       *
       * @param text the text
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      OutputBuffer &
      append(const std::string_view text) {
         if (!text.empty()) {
            const char *source = text.data();
            const char *const old_block = data_.get();
            if (old_block != nullptr && std::less_equal<>()(old_block, source) &&
                std::less<>()(source, old_block + size_)) [[unlikely]] {
               const std::size_t offset = static_cast<std::size_t>(source - old_block);
               ensure(size_ + text.size());
               source = data_.get() + offset;
            } else {
               ensure(size_ + text.size());
            }
            std::memmove(data_.get() + size_, source, text.size());
            size_ += text.size();
         }
         return *this;
      }

      /** @brief Append a C string
       *
       * nullptr appends nothing. A `std::ostream` set its badbit instead and dropped all further output.
       * Never pass a pointer into this buffer's own text: that text is not NUL terminated (use append(view())).
       *
       * @param text the string, or nullptr
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      OutputBuffer &
      append(const char *text) {
         if (text != nullptr) {
            append(std::string_view(text));
         }
         return *this;
      }

      /** @brief Append one character
       * @param ch the character
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      OutputBuffer &
      append(const char ch) {
         ensure(size_ + 1);
         data_.get()[size_++] = ch;
         return *this;
      }

      /** @brief Refused: a number, a bool or an enumerator would be appended as a raw character
       *
       * `os << count` printed digits; `append(count)` would convert to the char overload. Use format(); a double
       * needs `{:g}` to print what `<<` printed.
       *
       * @tparam T an arithmetic type other than char, or an enumeration
       * @return nothing, deleted
       */
      template<typename T>
         requires ((std::is_arithmetic_v<T> && !std::is_same_v<T, char>) || std::is_enum_v<T>)
      OutputBuffer &
      append(T) = delete;

      /** @brief Append a character several times
       * @param count how often
       * @param ch the character
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      OutputBuffer &
      append(const std::size_t count, const char ch) {
         if (count > 0) {
            ensure(size_ + count);
            std::memset(data_.get() + size_, ch, count);
            size_ += count;
         }
         return *this;
      }

      /** @brief Append the indentation of a nesting level, INDENT_WIDTH spaces per level
       *
       * Replaces `os << std::string(level * 3, ' ')` without the temporary string.
       *
       * @param level the nesting level
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      OutputBuffer &
      indent(const std::size_t level) {
         return append(level * INDENT_WIDTH, ' ');
      }

      /** @brief Append the arguments formatted by std::format
       *
       * Formats into a buffer on the stack and appends it in one piece, without a temporary string; a text longer
       * than that buffer is formatted a second time straight into the grown block. (std::format_to() with a
       * back_inserter would push every character on its own.) If formatting throws, the text is unchanged.
       *
       * Note for converted views: `{}` prints a bool as `true`/`false` and an `int8_t`/`uint8_t` as a number,
       * where `<<` printed `1`/`0` and a character; a double needs `{:g}` to print what `<<` printed.
       *
       * Precondition: no argument may view this buffer's own text (e.g. its view()). A result longer than
       * FORMAT_CHUNK grows the block before the second formatting pass, which would then read freed memory.
       *
       * @tparam Args the types of the arguments
       * @param fmt the format string, checked at compile time
       * @param args the arguments
       * @return this buffer
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      template<typename... Args>
      OutputBuffer &
      format(const std::format_string<const Args &...> fmt, const Args &... args) {
         char chunk[FORMAT_CHUNK];
         const auto result = std::format_to_n(chunk, FORMAT_CHUNK, fmt, args...);
         const auto size = static_cast<std::size_t>(result.size);
         if (size <= FORMAT_CHUNK) {
            return append(std::string_view(chunk, size));
         }
         ensure(size_ + size);
         std::format_to_n(data_.get() + size_, result.size, fmt, args...);
         size_ += size;
         return *this;
      }

      /** @brief Make room for a text of a known size, so that appending does not reallocate
       * @param capacity the size in bytes the text is expected to reach
       * @throw std::bad_alloc if the length would overflow; the text is unchanged then
       */
      void
      reserve(const std::size_t capacity) {
         ensure(capacity);
      }

      /** @brief The size of the text
       * @return the size in bytes
       */
      [[nodiscard]] std::size_t
      size() const noexcept {
         return size_;
      }

      /** @brief Whether nothing was appended since construction, release() or clear()
       * @return true if the text is empty
       */
      [[nodiscard]] bool
      empty() const noexcept {
         return size_ == 0;
      }

      /** @brief The text, without a copy
       * @return the text, not NUL terminated; valid until the buffer is changed or destroyed
       */
      [[nodiscard]] std::string_view
      view() const noexcept {
         return {data_.get(), size_};
      }

      [[nodiscard]] char *
      release();

      /** @brief Drop the text, keep the block */
      void
      clear() noexcept {
         size_ = 0;
      }

      [[nodiscard]] bool
      write_to(int fd) const;
   };
}
