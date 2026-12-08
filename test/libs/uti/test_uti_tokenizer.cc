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
 * @brief Module test of ocs::uti::Tokenizer: every result is compared with the removed sge_strtok_r() on the same
 *        input, whose code this file keeps as a frozen reference
 */

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "uti/ocs_Tokenizer.h"

#include "ocs_module_test.h"

/**
 * @name Frozen reference of the removed sge_strtok_r() and sge_strtok()
 *
 * The tokenizer replaced sge_strtok_r() and sge_strtok() of libs/uti, which are gone from the library. Their
 * splitting is kept here, file-local and unchanged except for the parser state, as the oracle every result of
 * ocs::uti::Tokenizer is compared with. Do not change it to match the tokenizer: its value is that it is the old
 * behaviour. The one deviation: isspace() gets the character as unsigned char, the old code passed a negative
 * value for a byte above 127, which is undefined; in the "C" locale both say such a byte is no space.
 * @{
 */
namespace {

   /** @brief Parser state of reference_strtok_r(), the context of the removed sge_strtok_r() */
   struct ReferenceState {
      std::string copy;   ///< the writable copy the tokens point into; never resized after the first call
      char *pos{nullptr}; ///< position reached in copy, nullptr until a call has returned a token
   };

   /**
    * @brief Whether @p c separates tokens, the IS_DELIMITOR() macro of the removed code
    * @param c         the character, not '\0'
    * @param delimiter the delimiter characters, nullptr selects isspace()
    * @return true if @p c is a delimiter
    */
   bool
   is_reference_delimiter(const char c, const char *const delimiter) {
      return delimiter != nullptr ? std::strchr(delimiter, c) != nullptr
                                  : std::isspace(static_cast<unsigned char>(c)) != 0;
   }

   /**
    * @brief Cut the next token out of a writable string, the loop both removed functions shared
    * @param start     where the search starts, may be nullptr (no token)
    * @param delimiter the delimiter characters, nullptr selects isspace()
    * @param pos       set behind the token (behind the delimiter that ended it, which is overwritten with
    *                  '\0'); left unchanged when no token is found
    * @return the token, or nullptr if only delimiters are left
    */
   char *
   next_reference_token(char *start, const char *const delimiter, char *&pos) {
      if (start == nullptr) {
         return nullptr;
      }
      while (*start != '\0' && is_reference_delimiter(*start, delimiter)) {
         ++start;
      }
      if (*start == '\0') {
         return nullptr;
      }
      char *end = start;
      while (*end != '\0' && !is_reference_delimiter(*end, delimiter)) {
         ++end;
      }
      if (*end != '\0') {
         *end++ = '\0';
      }
      pos = end;
      return start;
   }

   /**
    * @brief The removed sge_strtok_r(): a first call with @p str copies it, later calls with nullptr continue
    *
    * A first call that finds no token leaves the position unset, so no later call finds one, whatever its set.
    *
    * @param str       the string for the first call, nullptr for the following ones
    * @param delimiter the delimiter characters of this call, nullptr selects isspace()
    * @param state     the parser state; a call with @p str replaces it
    * @return the token, valid while @p state is not replaced or destroyed; nullptr if there is none
    */
   char *
   reference_strtok_r(const char *const str, const char *const delimiter, ReferenceState &state) {
      char *start = state.pos;
      if (str != nullptr) {
         state = ReferenceState{str};
         start = state.copy.data();
      }
      return next_reference_token(start, delimiter, state.pos);
   }

   /**
    * @brief The removed sge_strtok(), the variant with one static state
    *
    * Unlike reference_strtok_r() a call with @p str sets the position at once, so after a first call without a
    * token a later call with another set can still find one.
    *
    * @param str       the string for the first call, nullptr for the following ones
    * @param delimiter the delimiter characters of this call, nullptr selects isspace()
    * @return the token, valid until the next call with @p str; nullptr if there is none
    */
   char *
   reference_strtok(const char *const str, const char *const delimiter) {
      static ReferenceState state;
      if (str != nullptr) {
         state = ReferenceState{str};
         state.pos = state.copy.data();
      }
      return next_reference_token(state.pos, delimiter, state.pos);
   }

} // namespace
/** @} */

/** @brief What a tokenizer gave: the tokens up to the first call without one, and those of the calls after it */
struct Result {
   std::vector<std::string> tokens;    ///< the tokens up to the first call that gave none
   std::vector<std::string> after_end; ///< the tokens of the further calls, with changing delimiter strings

   /** @brief Equal results
    * @param other the other result
    * @return true if both token lists are the same
    */
   bool operator==(const Result &other) const = default;
};

/** @brief Number of calls made after the first call that gave no token */
static constexpr std::size_t calls_after_end = 4;

/**
 * @brief The delimiter string of the call @p n after the end: all strings of the sequence in turn, so that
 *        a set other than the one of the call that gave no token comes up
 * @param delimiters the delimiter strings per call
 * @param n          number of the call after the end, from 0
 * @return the delimiter string, may be nullptr
 */
static const char *
delimiter_after_end(const std::vector<const char *> &delimiters, const std::size_t n) {
   return delimiters[n % delimiters.size()];
}

/**
 * @brief The delimiter string of call @p i
 * @param delimiters the delimiter strings per call; the last one is used for all further calls
 * @param i          number of the call, from 0
 * @return the delimiter string, may be nullptr
 */
static const char *
delimiter_of_call(const std::vector<const char *> &delimiters, const std::size_t i) {
   return delimiters[i < delimiters.size() ? i : delimiters.size() - 1];
}

/**
 * @brief Tokenize with the reference of the removed sge_strtok_r()
 * @param input      the string, may be nullptr
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return the result
 */
static Result
old_tokens(const char *const input, const std::vector<const char *> &delimiters) {
   Result r;
   ReferenceState context;
   if (input == nullptr) {
      // sge_strtok_r(nullptr, ..., &context) with context nullptr logged an error and gave no token
      if (const char *t = reference_strtok_r(nullptr, delimiter_of_call(delimiters, 0), context); t != nullptr) {
         r.after_end.emplace_back(t);
      }
      return r;
   }
   std::size_t i = 0;
   for (const char *t = reference_strtok_r(input, delimiter_of_call(delimiters, i), context); t != nullptr;
        t = reference_strtok_r(nullptr, delimiter_of_call(delimiters, ++i), context)) {
      r.tokens.emplace_back(t);
   }
   for (std::size_t n = 0; n < calls_after_end; ++n) {
      if (const char *t = reference_strtok_r(nullptr, delimiter_after_end(delimiters, n), context); t != nullptr) {
         r.after_end.emplace_back(t);
      }
   }
   return r;
}

/**
 * @brief Tokenize with the reference of the removed sge_strtok(), the variant with the static buffer
 * @param input      the string, not nullptr (reference_strtok(nullptr, ...) continues the previous string)
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return the result
 */
static Result
static_tokens(const char *const input, const std::vector<const char *> &delimiters) {
   Result r;
   std::size_t i = 0;
   for (const char *t = reference_strtok(input, delimiter_of_call(delimiters, i)); t != nullptr;
        t = reference_strtok(nullptr, delimiter_of_call(delimiters, ++i))) {
      r.tokens.emplace_back(t);
   }
   for (std::size_t n = 0; n < calls_after_end; ++n) {
      if (const char *t = reference_strtok(nullptr, delimiter_after_end(delimiters, n)); t != nullptr) {
         r.after_end.emplace_back(t);
      }
   }
   return r;
}

/**
 * @brief Tokenize with ocs::uti::Tokenizer
 * @param tok        the tokenizer, constructed with delimiter_of_call(delimiters, 0)
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return the result
 */
static Result
new_tokens(ocs::uti::Tokenizer tok, const std::vector<const char *> &delimiters) {
   Result r;
   std::size_t i = 0;
   for (auto t = tok.next(delimiter_of_call(delimiters, i)); t; t = tok.next(delimiter_of_call(delimiters, ++i))) {
      r.tokens.emplace_back(*t);
   }
   for (std::size_t n = 0; n < calls_after_end; ++n) {
      if (const auto t = tok.next(delimiter_after_end(delimiters, n))) {
         r.after_end.emplace_back(*t);
      }
   }
   return r;
}

/**
 * @brief Tokenize with ocs::uti::Tokenizer::next_string(), the variant that copies
 * @param tok        the tokenizer, constructed with delimiter_of_call(delimiters, 0)
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return the result; a token whose c_str() is not as long as the token (no NUL termination) is recorded
 *         as "<not terminated>"
 */
static Result
new_string_tokens(ocs::uti::Tokenizer tok, const std::vector<const char *> &delimiters) {
   Result r;
   const auto take = [](std::vector<std::string> &into, const std::string &t) {
      into.emplace_back(std::strlen(t.c_str()) == t.size() ? t : std::string{"<not terminated>"});
   };
   std::size_t i = 0;
   for (auto t = tok.next_string(delimiter_of_call(delimiters, i)); t;
        t = tok.next_string(delimiter_of_call(delimiters, ++i))) {
      take(r.tokens, *t);
   }
   for (std::size_t n = 0; n < calls_after_end; ++n) {
      if (const auto t = tok.next_string(delimiter_after_end(delimiters, n))) {
         take(r.after_end, *t);
      }
   }
   return r;
}

/**
 * @brief Whether next_string() agrees with sge_strtok_r()
 * @param input      the string, may be nullptr
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return true if the results are equal
 */
static bool
same_string(const char *const input, const std::vector<const char *> &delimiters) {
   return new_string_tokens(ocs::uti::Tokenizer{input, delimiter_of_call(delimiters, 0)}, delimiters) ==
          old_tokens(input, delimiters);
}

/**
 * @brief Whether the tokenizer agrees with sge_strtok_r() (and sge_strtok() for an input that is not nullptr)
 * @param input      the string, may be nullptr
 * @param delimiters the delimiter strings per call, see delimiter_of_call()
 * @return true if all results are equal
 */
static bool
same(const char *const input, const std::vector<const char *> &delimiters) {
   const Result expected = old_tokens(input, delimiters);
   if (new_tokens(ocs::uti::Tokenizer{input, delimiter_of_call(delimiters, 0)}, delimiters) != expected) {
      return false;
   }
   if (input == nullptr) {
      return true;
   }
   // the std::string_view constructor too
   if (new_tokens(ocs::uti::Tokenizer{std::string_view{input}, delimiter_of_call(delimiters, 0)}, delimiters) !=
       expected) {
      return false;
   }
   // sge_strtok() keeps the position of a first call that found nothing, sge_strtok_r() does not: compare the
   // calls after the end only when sge_strtok_r() returned a token
   const Result from_static = static_tokens(input, delimiters);
   return expected.tokens.empty() ? from_static.tokens == expected.tokens : from_static == expected;
}

/**
 * @brief Whether the tokenizer agrees with sge_strtok_r() with one delimiter string for all calls
 * @param input     the string, may be nullptr
 * @param delimiter the delimiter string, may be nullptr
 * @return true if all results are equal
 */
static bool
same(const char *const input, const char *const delimiter) {
   return same(input, std::vector<const char *>{delimiter});
}

/**
 * @brief The tokens the tokenizer gives
 * @param input     the string
 * @param delimiter the delimiter string, may be nullptr
 * @return the tokens
 */
static std::vector<std::string>
tokens_of(const std::string_view input, const char *const delimiter) {
   std::vector<std::string> v;
   ocs::uti::Tokenizer tok{input, delimiter};
   while (auto t = tok.next()) {
      v.emplace_back(*t);
   }
   return v;
}

/** @brief The cases the ticket names: delimiters at both ends, runs, empty input, nullptr and "" delimiters */
static void
test_basic() {
   CHECK(1, "plain list", same("a,b,c", ","));
   CHECK(2, "leading delimiter", same(",a,b", ","));
   CHECK(3, "trailing delimiter", same("a,b,", ","));
   CHECK(4, "run of delimiters", same("a,,,b", ","));
   CHECK(5, "delimiters at both ends and inside", same(",,a,,b,,", ","));
   CHECK(6, "empty input", same("", ","));
   CHECK(7, "input nullptr", same(nullptr, ","));
   CHECK(8, "input of delimiters only", same(",,,", ","));
   CHECK(9, "single character", same("a", ","));
   CHECK(10, "single delimiter", same(",", ","));
   CHECK(11, "delimiter nullptr selects whitespace", same(" a b\tc\n\v\f\rd  ", nullptr));
   CHECK(12, "delimiter nullptr, whitespace only", same(" \t\n ", nullptr));
   CHECK(13, "delimiter nullptr, empty input", same("", nullptr));
   CHECK(14, "empty delimiter string: no delimiter", same(" a,b c ", ""));
   CHECK(15, "empty delimiter string, empty input", same("", ""));
   CHECK(16, "several delimiters", same("a,b;c:d e;;,f", ",;: "));
   CHECK(17, "a delimiter repeated in the set", same(",a,,b,", ",,,"));
   CHECK(18, "no delimiter in the input", same("abc", ","));
   CHECK(19, "bytes above 127", same("\xe4\xf6,\xfc;\xa0x", ",;"));
   CHECK(20, "bytes above 127 as delimiters", same("a\xe4" "b\xe4\xe4" "c", "\xe4"));
   CHECK(21, "bytes above 127 with whitespace", same("\xa0 a\xa0 b", nullptr));
}

/** @brief Another delimiter string for one call, the sge_strtok_r(nullptr, other, &ctx) idiom */
static void
test_switch() {
   CHECK(30, "key=value, then the rest of the line", same("key=value with = signs\nnext", {"=", "\n"}));
   CHECK(31, "the delimiter that ended a token is consumed with that call's set", same("a==b", {"=", "\n"}));
   CHECK(32, "the new set skips its leading delimiters", same("a=\n\nb\nc", {"=", "\n"}));
   CHECK(33, "back and forth between two sets", same("a,b c,d e", {",", " ", ",", " "}));
   CHECK(34, "switch to whitespace", same("a, b c", {",", nullptr}));
   CHECK(35, "switch to the empty set takes the rest", same("a,b,,c ", {",", ""}));
   CHECK(36, "switch from the empty set", same("a,b", {"", ","}));
   CHECK(37, "switch after the last token", same("a,", {",", "x"}));
   CHECK(38, "a call without a token consumes nothing: another set finds the skipped delimiters",
         same("a,;", {",", ";"}) && old_tokens("a,;", {",", ";"}).after_end == std::vector<std::string>{";"});
   CHECK(39, "a first call without a token ends the tokenizing for every set",
         same("::", {":", ","}) && old_tokens("::", {":", ","}).after_end.empty());
}

/** @brief A long input, and a view that is not NUL-terminated */
static void
test_long() {
   std::string input;
   std::size_t count = 0;
   for (int i = 0; i < 20000; ++i) {
      input += std::string(static_cast<std::size_t>(i % 17 + 1), static_cast<char>('a' + i % 26));
      input += i % 5 == 0 ? ",;" : (i % 3 == 0 ? ";" : ",");
      ++count;
   }
   CHECK(40, "long input agrees", same(input.c_str(), ",;"));
   CHECK(41, "long input gives every token", tokens_of(input, ",;").size() == count);

   const std::string_view whole{"a,b,c"};
   const std::vector<std::string> prefix_tokens = tokens_of(whole.substr(0, 3), ",");
   CHECK(42, "a view that ends inside the string splits only the view",
         prefix_tokens == old_tokens(std::string{whole.substr(0, 3)}.c_str(), {","}).tokens);
   CHECK(43, "a view that starts inside the string",
         tokens_of(whole.substr(2), ",") == old_tokens(std::string{whole.substr(2)}.c_str(), {","}).tokens);
}

/** @brief Random inputs and delimiter changes, compared with sge_strtok_r() and sge_strtok() */
static void
test_random() {
   static constexpr std::string_view alphabet = "ab,; \t:\n\v\f\r\xa0\xe4";
   static const std::vector<const char *> sets = {",", ";", ",;", " ", " \t\n", ":", "", nullptr, "ab", "\xe4"};
   std::mt19937 gen(347); // a fixed seed: a failure can be repeated
   std::uniform_int_distribution<std::size_t> len(0, 24);
   std::uniform_int_distribution<std::size_t> chr(0, alphabet.size() - 1);
   std::uniform_int_distribution<std::size_t> set(0, sets.size() - 1);
   std::uniform_int_distribution<std::size_t> calls(1, 6);
   int mismatches = 0;
   for (int i = 0; i < 20000; ++i) {
      std::string input;
      for (std::size_t n = len(gen); n > 0; --n) {
         input += alphabet[chr(gen)];
      }
      std::vector<const char *> delimiters;
      for (std::size_t n = calls(gen); n > 0; --n) {
         delimiters.push_back(sets[set(gen)]);
      }
      if (!same(input.c_str(), delimiters)) {
         ++mismatches;
         printf("mismatch in random input %d:", i); // the bytes in hex, the input has control characters
         for (const unsigned char c : input) {
            printf(" %02x", c);
         }
         printf("\n");
      }
   }
   CHECK(50, "20000 random inputs with random delimiter changes agree", mismatches == 0);
}

/**
 * @brief Count the tokens at compile time
 * @param input     the string
 * @param delimiter the delimiter string, may be nullptr
 * @return the number of tokens
 */
static constexpr int
count_tokens(const std::string_view input, const char *const delimiter) {
   int n = 0;
   for ([[maybe_unused]] const std::string_view t : ocs::uti::Tokens(input, delimiter)) {
      ++n;
   }
   return n;
}

static_assert(count_tokens(",a,,b,", ",") == 2);
static_assert(count_tokens(" a\tb\n", nullptr) == 2);
static_assert(count_tokens("a,b", "") == 1);
static_assert(count_tokens("", ",") == 0);

// a temporary std::string would dangle
static_assert(!std::is_constructible_v<ocs::uti::Tokenizer, std::string &&, const char *>);
static_assert(!std::is_constructible_v<ocs::uti::Tokens, std::string &&, const char *>);
static_assert(std::is_constructible_v<ocs::uti::Tokenizer, const std::string &, const char *>);
// the iterator points into the range: it can be neither copied nor moved
static_assert(!std::is_copy_constructible_v<ocs::uti::Tokens> && !std::is_move_constructible_v<ocs::uti::Tokens>);
static_assert(!std::is_copy_assignable_v<ocs::uti::Tokens> && !std::is_move_assignable_v<ocs::uti::Tokens>);

/** @brief next_string(): the cases of the other scenarios and random inputs, through the copying variant */
static void
test_string() {
   CHECK(70, "edge cases", same_string("a,b,c", {","}) && same_string(",,a,,b,,", {","}) &&
                           same_string("", {","}) && same_string(nullptr, {","}) && same_string(",,,", {","}) &&
                           same_string(" a b\tc\n\v\f\rd  ", {nullptr}) && same_string(" a,b c ", {""}) &&
                           same_string("a,b;c:d e;;,f", {",;: "}));
   CHECK(71, "delimiter changes", same_string("key=value with = signs\nnext", {"=", "\n"}) &&
                                  same_string("a==b", {"=", "\n"}) && same_string("a,;", {",", ";"}) &&
                                  same_string("::", {":", ","}) && same_string("a,b c,d e", {",", " ", ",", " "}));

   std::string input;
   for (int i = 0; i < 5000; ++i) {
      input += std::string(static_cast<std::size_t>(i % 13 + 1), static_cast<char>('a' + i % 26)) + ",; "[i % 3];
   }
   CHECK(72, "long input", same_string(input.c_str(), {",; "}));

   static constexpr std::string_view alphabet = "ab,; \t:\n\xe4";
   static const std::vector<const char *> sets = {",", ";", ",;", " ", "", nullptr, "\xe4"};
   std::mt19937 gen(3470);
   std::uniform_int_distribution<std::size_t> len(0, 24);
   std::uniform_int_distribution<std::size_t> chr(0, alphabet.size() - 1);
   std::uniform_int_distribution<std::size_t> set(0, sets.size() - 1);
   std::uniform_int_distribution<std::size_t> calls(1, 6);
   int mismatches = 0;
   for (int i = 0; i < 5000; ++i) {
      std::string random_input;
      for (std::size_t n = len(gen); n > 0; --n) {
         random_input += alphabet[chr(gen)];
      }
      std::vector<const char *> delimiters;
      for (std::size_t n = calls(gen); n > 0; --n) {
         delimiters.push_back(sets[set(gen)]);
      }
      mismatches += same_string(random_input.c_str(), delimiters) ? 0 : 1;
   }
   CHECK(73, "5000 random inputs agree", mismatches == 0);

   const char *const buffer = "ab,cd";
   ocs::uti::Tokenizer tok{buffer, ","};
   const auto first = tok.next_string();
   const auto second = tok.next();
   CHECK(74, "next_string() and next() share the position, the copy is not a view into the input",
         first == "ab" && first->c_str() != buffer && second == "cd" && !tok.next_string().has_value());
}

/** @brief The range form, the run-time form of the compile-time checks, and the NUL byte */
static void
test_range() {
   const std::string input = " ,a,,bc;d, ";
   std::vector<std::string> v;
   for (const std::string_view t : ocs::uti::Tokens(input, ",;")) {
      v.emplace_back(t);
   }
   CHECK(60, "the range gives the tokens of sge_strtok_r()", v == old_tokens(input.c_str(), {",;"}).tokens);

   const char *const none = nullptr;
   int n = 0;
   for ([[maybe_unused]] const std::string_view t : ocs::uti::Tokens(none, ",")) {
      ++n;
   }
   CHECK(61, "the range over nullptr is empty", n == 0);
   CHECK(62, "the compile-time counts hold at run time",
         count_tokens(",a,,b,", ",") == 2 && count_tokens(" a\tb\n", nullptr) == 2 && count_tokens("a,b", "") == 1);

   // no counterpart in sge_strtok_r(), whose input ends at the first NUL: a documented property of the view
   const std::string with_nul{"a\0b,c", 5};
   const std::vector<std::string> nul_tokens{std::string{"a\0b", 3}, "c"};
   CHECK(63, "a NUL byte inside the view is an ordinary character", tokens_of(with_nul, ",") == nul_tokens);

   const char *const buffer = " ab c";
   ocs::uti::Tokenizer tok{buffer, " "};
   const auto first = tok.next();
   CHECK(64, "a token points into the input, it is not copied",
         first.has_value() && first->data() == buffer + 1 && first->size() == 2);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"TOKENIZER-01", "edge cases",
       "the tokenizer splits like sge_strtok_r() at the edges the ticket names",
       {"tokenize each input with sge_strtok_r(), sge_strtok() and the tokenizer"},
       "the tokens and the behaviour after the last token are equal",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21}, test_basic},
      {"TOKENIZER-02", "delimiter change",
       "another delimiter string for one call works like sge_strtok_r(nullptr, other, &ctx)",
       {"tokenize with a delimiter string per call, with all three functions"},
       "the tokens are equal",
       {}, {30, 31, 32, 33, 34, 35, 36, 37, 38, 39}, test_switch},
      {"TOKENIZER-03", "long input and partial views",
       "a long input and views that are not NUL-terminated",
       {"tokenize 20000 tokens", "tokenize a prefix and a suffix view of a string"},
       "the tokens are equal to those of sge_strtok_r() on a copy",
       {}, {40, 41, 42, 43}, test_long},
      {"TOKENIZER-04", "random inputs",
       "random inputs and delimiter changes",
       {"generate 20000 inputs and delimiter sequences with a fixed seed", "compare all three functions"},
       "no mismatch",
       {}, {50}, test_random},
      {"TOKENIZER-05", "range form",
       "the range form, nullptr input, a NUL byte and views into the input",
       {"iterate with ocs::uti::Tokens", "tokenize a view with a NUL byte"},
       "the range gives the tokens of sge_strtok_r(), a NUL byte does not split",
       {}, {60, 61, 62, 63, 64}, test_range},
      {"TOKENIZER-06", "copying variant",
       "next_string() gives NUL-terminated copies of the tokens sge_strtok_r() gives",
       {"tokenize the edge cases, delimiter changes, a long and random inputs with next_string()",
        "mix next_string() and next() on one tokenizer"},
       "the copies are NUL-terminated and equal to the tokens of sge_strtok_r()",
       {}, {70, 71, 72, 73, 74}, test_string},
   });
}
