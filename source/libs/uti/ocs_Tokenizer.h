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
 * @brief A thread-safe tokenizer over std::string_view with the semantics of sge_strtok_r()
 *
 * The tokenizer replaced sge_strtok_r() and sge_strtok(), which are removed from libs/uti (CS-347); their code is
 * kept as the frozen reference of test/libs/uti/test_uti_tokenizer.cc.
 *
 * Splitting rules, the same as those of sge_strtok_r():
 * - every character of the delimiter string separates, a run of delimiters counts as one,
 *   leading and trailing delimiters give no empty token
 * - a delimiter string nullptr selects the characters for which isspace() is true (current locale)
 * - an empty delimiter string "" has no delimiter: the whole rest of the input is one token
 * - an empty input, or an input nullptr, gives no token
 * - the delimiter set can be changed from one next() call to the next; the delimiter that ended a
 *   token is consumed by the call that returned the token, with that call's set
 * - a call that finds no token consumes nothing: a later call with another delimiter set can still find
 *   one (sge_strtok_r() keeps its position when it returns nullptr); "a,;" gives "a" with ",", nothing
 *   with ";", then ";" with ","
 * - but if the very first call finds no token, no later call finds one, whatever the set (sge_strtok_r()
 *   records a position only when it returns a token); sge_strtok() differs here, it would continue
 *
 * Unlike sge_strtok_r() nothing is copied and nothing is written: a token is a view into the input,
 * it is not NUL-terminated, and the input must outlive the tokens and the tokenizer and must not change
 * while it is split (sge_strtok_r() worked on its own copy). A temporary std::string is rejected, but a
 * view or c_str() of a temporary is not: keep the string in a variable. A NUL byte inside
 * the view is an ordinary character that never separates (sge_strtok_r() cannot see one: its input
 * ends there).
 */

#include <cctype>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace ocs::uti {

   /** @brief Splits a string into tokens like sge_strtok_r(), without copying or modifying it
    *
    * @code
    * ocs::uti::Tokenizer tok(str, ",");
    * while (auto t = tok.next()) {
    *    use(*t);
    * }
    * @endcode
    */
   class Tokenizer {
   public:
      /** @brief Tokenizer over a view
       *
       * @param input     the string to split; it must outlive the tokenizer and every token
       * @param delimiter the default delimiter characters of next(), nullptr selects isspace(); the pointer
       *                  is kept, the string must outlive the tokenizer
       */
      constexpr Tokenizer(const std::string_view input, const char *const delimiter) noexcept
         : input_{input}, delimiter_{delimiter} {}

      /** @brief Tokenizer over a C string, which may be nullptr
       *
       * @param input     the NUL-terminated string to split, nullptr gives no token; it must outlive the
       *                  tokenizer and every token
       * @param delimiter the default delimiter characters of next(), nullptr selects isspace(); the pointer
       *                  is kept, the string must outlive the tokenizer
       */
      constexpr Tokenizer(const char *const input, const char *const delimiter) noexcept
         : input_{input != nullptr ? std::string_view{input} : std::string_view{}}, delimiter_{delimiter} {}

      /** @brief A temporary std::string would die before its tokens are used
       *
       * @param input     the temporary string
       * @param delimiter the delimiter characters
       */
      Tokenizer(std::string &&input, const char *delimiter) = delete;

      /** @brief The next token, split at the delimiters given to the constructor
       *
       * @return the token, or no value when the input is exhausted
       */
      [[nodiscard]] constexpr std::optional<std::string_view>
      next() noexcept {
         return next(delimiter_);
      }

      /** @brief The next token, split at @p delimiter for this call only (the `str == nullptr` call of
       *         sge_strtok_r() with another delimiter string)
       *
       * @param delimiter the delimiter characters of this call, nullptr selects isspace()
       * @return the token, or no value when only delimiters of this call's set are left
       */
      [[nodiscard]] constexpr std::optional<std::string_view>
      next(const char *const delimiter) noexcept {
         const std::string_view set = delimiter != nullptr ? std::string_view{delimiter} : std::string_view{};
         const bool whitespace = delimiter == nullptr;
         const std::size_t size = input_.size();

         std::size_t start = pos_;
         while (start < size && is_delimiter(input_[start], set, whitespace)) {
            ++start;
         }
         if (start == size) {
            if (!found_) {
               pos_ = size; // nothing found by the first call: sge_strtok_r() never finds anything afterwards
            }
            return std::nullopt; // otherwise the skipped delimiters stay unconsumed, as in sge_strtok_r()
         }
         std::size_t end = start;
         while (end < size && !is_delimiter(input_[end], set, whitespace)) {
            ++end;
         }
         // the delimiter that ended the token belongs to this call, like in sge_strtok_r()
         pos_ = end < size ? end + 1 : end;
         found_ = true;
         return input_.substr(start, end - start);
      }

      /** @brief The next token as a NUL-terminated copy, split at the delimiters given to the constructor
       *
       * For a token that goes on to a function that needs a C string (`c_str()`), or that must outlive the
       * input.
       *
       * @return the copy of the token, or no value when the input is exhausted
       */
      [[nodiscard]] std::optional<std::string>
      next_string() {
         return next_string(delimiter_);
      }

      /** @brief The next token as a NUL-terminated copy, split at @p delimiter for this call only
       *
       * @param delimiter the delimiter characters of this call, nullptr selects isspace()
       * @return the copy of the token, or no value when only delimiters of this call's set are left
       */
      [[nodiscard]] std::optional<std::string>
      next_string(const char *const delimiter) {
         if (const auto token = next(delimiter)) {
            return std::string{*token};
         }
         return std::nullopt;
      }

   private:
      /** @brief Whether @p c separates tokens
       *
       * @param c          the character
       * @param set        the delimiter characters, used when @p whitespace is false
       * @param whitespace true to test with isspace() instead of @p set
       * @return true if @p c is a delimiter
       */
      [[nodiscard]] static constexpr bool
      is_delimiter(const char c, const std::string_view set, const bool whitespace) noexcept {
         if (!whitespace) {
            return set.find(c) != std::string_view::npos;
         }
         if (std::is_constant_evaluated()) {
            // the "C" locale; at run time isspace() follows the current locale, as in sge_strtok_r()
            return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
         }
         return std::isspace(static_cast<unsigned char>(c)) != 0;
      }

      std::string_view input_;       ///< the string that is split
      const char *delimiter_;        ///< default delimiter characters, nullptr selects isspace()
      std::size_t pos_{0};           ///< first character not yet consumed
      bool found_{false};            ///< a token was returned
   };

   /** @brief The tokens of a string as a range, for a range-based for loop
    *
    * @code
    * for (const std::string_view t : ocs::uti::Tokens(str, ",")) {
    *    use(t);
    * }
    * @endcode
    *
    * A single pass: call begin() once, it reads the first token. The range can be neither copied nor
    * moved, the iterator points to the tokenizer inside it; a range-based for loop needs neither.
    */
   class Tokens {
   public:
      /** @brief Input iterator over the tokens; equal to std::default_sentinel once they are exhausted */
      class iterator {
      public:
         using iterator_concept = std::input_iterator_tag; ///< a single-pass range
         using value_type = std::string_view;      ///< a token
         using difference_type = std::ptrdiff_t;   ///< required by std::input_iterator

         /** @brief An iterator that is already at the end */
         constexpr iterator() noexcept = default;

         /** @brief Iterator positioned on the first token of @p tokenizer
          *
          * @param tokenizer the tokenizer it advances, must outlive the iterator
          */
         constexpr explicit iterator(Tokenizer *const tokenizer) noexcept
            : tokenizer_{tokenizer}, current_{tokenizer->next()} {}

         /** @brief The current token
          *
          * @return the token; only valid while the iterator is not at the end
          */
         [[nodiscard]] constexpr std::string_view
         operator*() const noexcept {
            return *current_;
         }

         /** @brief Advance to the next token
          *
          * @return this iterator
          */
         constexpr iterator &
         operator++() noexcept {
            current_ = tokenizer_->next();
            return *this;
         }

         /** @brief Advance to the next token (single pass, the old position is not kept) */
         constexpr void
         operator++(int) noexcept {
            ++*this;
         }

         /** @brief Whether the tokens are exhausted
          *
          * @param it       the iterator
          * @param sentinel the end marker
          * @return true when @p it has no current token
          */
         [[nodiscard]] friend constexpr bool
         operator==(const iterator &it, [[maybe_unused]] std::default_sentinel_t sentinel) noexcept {
            return !it.current_.has_value();
         }

      private:
         Tokenizer *tokenizer_{nullptr};             ///< the tokenizer that is advanced
         std::optional<std::string_view> current_;   ///< the current token, none at the end
      };

      /** @brief Range over the tokens of a view
       *
       * @param input     the string to split; it must outlive the range and every token
       * @param delimiter the delimiter characters, nullptr selects isspace()
       */
      constexpr Tokens(const std::string_view input, const char *const delimiter) noexcept
         : tokenizer_{input, delimiter} {}

      /** @brief Range over the tokens of a C string, which may be nullptr
       *
       * @param input     the NUL-terminated string to split, nullptr gives no token; it must outlive the
       *                  range and every token
       * @param delimiter the delimiter characters, nullptr selects isspace()
       */
      constexpr Tokens(const char *const input, const char *const delimiter) noexcept
         : tokenizer_{input, delimiter} {}

      /** @brief A temporary std::string would die before its tokens are used
       *
       * @param input     the temporary string
       * @param delimiter the delimiter characters
       */
      Tokens(std::string &&input, const char *delimiter) = delete;

      /** @brief Not copyable: the iterator would point to the tokenizer of the original
       *
       * @param other the range
       */
      Tokens(const Tokens &other) = delete;

      /** @brief Not movable: the iterator would point to the tokenizer of the moved-from range
       *
       * @param other the range
       */
      Tokens(Tokens &&other) = delete;

      /** @brief Not copy-assignable, see the copy constructor
       *
       * @param other the range
       * @return this range
       */
      Tokens &operator=(const Tokens &other) = delete;

      /** @brief Not move-assignable, see the move constructor
       *
       * @param other the range
       * @return this range
       */
      Tokens &operator=(Tokens &&other) = delete;

      /** @brief Start the iteration
       *
       * @return iterator on the first token; call it once, the range is a single pass
       */
      [[nodiscard]] constexpr iterator
      begin() noexcept {
         return iterator{&tokenizer_};
      }

      /** @brief End of the iteration
       *
       * @return the sentinel
       */
      [[nodiscard]] static constexpr std::default_sentinel_t
      end() noexcept {
         return std::default_sentinel;
      }

   private:
      Tokenizer tokenizer_; ///< the tokenizer the iterator advances
   };

   static_assert(std::input_iterator<Tokens::iterator>);
   static_assert(std::sentinel_for<std::default_sentinel_t, Tokens::iterator>);

} // namespace ocs::uti
