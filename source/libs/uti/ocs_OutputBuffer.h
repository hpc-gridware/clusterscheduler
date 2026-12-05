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
 * ocs::OutputBuffer appends to one `std::string` instead:
 *
 * @code
 * ocs::OutputBuffer out;
 * out.format("{:<{}} {}\n", ocs::ascii_width("job_number:"), left_width, job_id);
 * out.indent(level).append("\"name\": ").append(name);
 * std::string text = out.take();   // no copy
 * @endcode
 *
 * Numbers go through std::format, which does not depend on a locale (no `L` in a spec). That is what the views
 * printed before: no stream of a procedure was imbued and no program sets the global C++ locale.
 *
 * A view, or a helper it calls, that still writes to a `std::ostream` gets stream(): a stream whose output is
 * appended to the same text, in order with what goes through the buffer directly. It is one stream for the
 * lifetime of the buffer, as the stream a view got passed before: its formatting state and its error state carry
 * over from one call to the next, so a badbit set once suppresses all later output through the stream (not the
 * direct appends). stream() goes away when nothing needs it any more; the XML writer lWriteElemXMLTo() is the
 * last user.
 */

#include <cstddef>
#include <format>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ocs {
   /** @brief Text buffer of a stored procedure's output
    *
    * Not copyable and not movable: the stream of stream() refers to the buffer.
    * Not thread safe; one buffer belongs to one rendering.
    */
   class OutputBuffer {
   public:
      static constexpr std::size_t INDENT_WIDTH = 3;   ///< Spaces per level of indent(), as the JSON views indent
      static constexpr std::size_t FORMAT_CHUNK = 256; ///< Text format() formats on the stack before appending

   private:
      class Stream;

      std::string text_;               ///< The text rendered so far
      std::unique_ptr<Stream> stream_; ///< The stream of stream(), created on first use

   public:
      OutputBuffer();
      explicit OutputBuffer(std::size_t capacity);
      ~OutputBuffer();

      OutputBuffer(const OutputBuffer &) = delete;
      OutputBuffer &operator=(const OutputBuffer &) = delete;
      OutputBuffer(OutputBuffer &&) = delete;
      OutputBuffer &operator=(OutputBuffer &&) = delete;

      /** @brief Append a text
       * @param text the text
       * @return this buffer
       */
      OutputBuffer &
      append(const std::string_view text) {
         text_.append(text);
         return *this;
      }

      /** @brief Append a C string
       *
       * nullptr appends nothing. A `std::ostream` set its badbit instead and dropped all further output.
       *
       * @param text the string, or nullptr
       * @return this buffer
       */
      OutputBuffer &
      append(const char *text) {
         if (text != nullptr) {
            text_.append(text);
         }
         return *this;
      }

      /** @brief Append one character
       * @param ch the character
       * @return this buffer
       */
      OutputBuffer &
      append(const char ch) {
         text_.push_back(ch);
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
       */
      OutputBuffer &
      append(const std::size_t count, const char ch) {
         text_.append(count, ch);
         return *this;
      }

      /** @brief Append the indentation of a nesting level, INDENT_WIDTH spaces per level
       *
       * Replaces `os << std::string(level * 3, ' ')` without the temporary string.
       *
       * @param level the nesting level
       * @return this buffer
       */
      OutputBuffer &
      indent(const std::size_t level) {
         text_.append(level * INDENT_WIDTH, ' ');
         return *this;
      }

      /** @brief Append the arguments formatted by std::format
       *
       * Formats into a buffer on the stack and appends it in one piece, without a temporary string; a text longer
       * than that buffer is formatted a second time straight into the grown text. (std::format_to() with a
       * back_inserter would push every character on its own.) If formatting throws, the text is unchanged.
       *
       * Note for converted views: `{}` prints a bool as `true`/`false` and an `int8_t`/`uint8_t` as a number,
       * where `<<` printed `1`/`0` and a character; a double needs `{:g}` to print what `<<` printed.
       *
       * @tparam Args the types of the arguments
       * @param fmt the format string, checked at compile time
       * @param args the arguments
       * @return this buffer
       */
      template<typename... Args>
      OutputBuffer &
      format(const std::format_string<const Args &...> fmt, const Args &... args) {
         char chunk[FORMAT_CHUNK];
         const auto result = std::format_to_n(chunk, FORMAT_CHUNK, fmt, args...);
         const auto size = static_cast<std::size_t>(result.size);
         if (size <= FORMAT_CHUNK) {
            text_.append(chunk, size);
         } else {
            const std::size_t old_size = text_.size();
            text_.resize(old_size + size);
            std::format_to_n(text_.data() + old_size, result.size, fmt, args...);
         }
         return *this;
      }

      /** @brief Make room for a text of a known size, so that appending does not reallocate
       * @param capacity the size in bytes the buffer is expected to reach
       */
      void
      reserve(const std::size_t capacity) {
         text_.reserve(capacity);
      }

      /** @brief The size of the text
       * @return the size in bytes
       */
      [[nodiscard]] std::size_t
      size() const noexcept {
         return text_.size();
      }

      /** @brief Whether nothing was appended since construction, take() or clear()
       * @return true if the text is empty
       */
      [[nodiscard]] bool
      empty() const noexcept {
         return text_.empty();
      }

      /** @brief The text, without a copy
       * @return the text; valid until the buffer is changed or destroyed
       */
      [[nodiscard]] std::string_view
      view() const noexcept {
         return text_;
      }

      /** @brief Take the text out of the buffer, without a copy
       *
       * The buffer is empty afterwards and can be used again; its capacity goes with the text.
       *
       * @return the text, owned by the caller
       */
      [[nodiscard]] std::string
      take() noexcept {
         return std::exchange(text_, std::string());
      }

      /** @brief Drop the text, keep the capacity */
      void
      clear() noexcept {
         text_.clear();
      }

      [[nodiscard]] bool
      write_to(int fd) const;

      std::ostream &
      stream();
   };
}
