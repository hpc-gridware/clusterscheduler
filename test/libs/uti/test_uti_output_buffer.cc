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
 * @brief Module test of ocs::OutputBuffer, the buffer the stored procedures render into (CS-3332)
 */

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <string>

#include <fcntl.h>
#include <unistd.h>

#include "uti/ocs_OutputBuffer.h"
#include "uti/ocs_FormatText.h"

#include "ocs_module_test.h"

/** @brief Whether ocs::OutputBuffer::append() takes a value of a type
 * @tparam T the type
 */
template<typename T>
concept appendable = requires(ocs::OutputBuffer &buffer, T value) { buffer.append(value); };

/**
 * @brief Every append() overload and indent() add exactly their text, in order
 *
 * @return nothing; CHECK records the results
 */
static void
test_append() {
   ocs::OutputBuffer out;
   const std::string text = "string";
   const char *null_text = nullptr;
   out.append(std::string_view("view")).append('|').append("literal").append('|').append(text).append('|')
      .append(null_text).append('|').append(3, '*').append('|').indent(2).append('|').indent(0).append('|');
   CHECK(1, "string_view, C string, std::string, char and count/char are appended in order",
         out.view() == "view|literal|string||***|      ||");
   ocs::OutputBuffer indented;
   indented.append(null_text).indent(1).append(null_text).indent(3);
   CHECK(2, "nullptr appends nothing, indent() appends INDENT_WIDTH spaces per level",
         ocs::OutputBuffer::INDENT_WIDTH == 3 && indented.view() == std::string(12, ' '));

   ocs::OutputBuffer empty;
   CHECK(3, "a new buffer is empty", empty.empty() && empty.size() == 0 && empty.view().empty());
}

/**
 * @brief format() appends what std::format returns, and what the views streamed before
 *
 * The views wrote integers, characters and strings with `<<` and padded fields with std::format. Both must come
 * out of format() byte for byte. A double is the exception: `<<` prints it like `{:g}`, not like `{}`, which is
 * what a view converted from `os << value` has to use.
 *
 * @return nothing; CHECK records the results
 */
static void
test_format() {
   ocs::OutputBuffer out;
   out.format("{:<{}} {}\n", ocs::ascii_width("job_number:"), 32, 4711U);
   out.format("{:<{}} {:>{}}: {}", ocs::ascii_width("usage"), 19, 1U, 11, "wallclock=00:00:01");
   const std::string expected = std::format("{:<{}} {}\n", ocs::ascii_width("job_number:"), 32, 4711U)
                                + std::format("{:<{}} {:>{}}: {}", ocs::ascii_width("usage"), 19, 1U, 11,
                                              "wallclock=00:00:01");
   CHECK(4, "padded fields as the plain views write them give std::format's output", out.view() == expected);

   std::ostringstream os;
   ocs::OutputBuffer numbers;
   const int32_t i = -42;
   const uint32_t u = 4294967295U;
   const int64_t l = -9223372036854775807LL;
   const uint64_t ul = 18446744073709551615ULL;
   os << i << ' ' << u << ' ' << l << ' ' << ul << ' ' << 'c' << ' ' << "text";
   numbers.format("{} {} {} {} {} {}", i, u, l, ul, 'c', "text");
   CHECK(5, "integers, a char and a string give what a default std::ostream gives", numbers.view() == os.view());

   bool same_g = true;
   for (const double d : {0.0, 0.1, 1.0, 1.5, 100.0, 123456.0, 1234567.0, 0.0001, 0.00001, 1e100, -2.25, 3e-9}) {
      std::ostringstream ds;
      ds << d;
      if (std::format("{:g}", d) != ds.view()) {
         printf("%.17g: {:g} gives %s, << gives %s\n", d, std::format("{:g}", d).c_str(), ds.str().c_str());
         same_g = false;
      }
   }
   CHECK(6, "a double formatted with {:g} gives what << gives, {} does not (1234567.0)",
         same_g && std::format("{}", 1234567.0) != "1.23457e+06");

   ocs::OutputBuffer partial;
   partial.append("kept");
   bool thrown = false;
   try {
      partial.format("|{:{}}|", "x", -1);
   } catch (const std::format_error &) {
      thrown = true;
   }
   CHECK(7, "a format that throws std::format_error leaves the text unchanged",
         thrown && partial.view() == "kept");

   ocs::OutputBuffer long_text;
   long_text.append("head|");
   const std::string value(1000, 'v');
   long_text.format("{:<{}}|{}|{}", ocs::ascii_width("label:"), 300, value, 42);
   const std::string expected_long = "head|" + std::format("{:<{}}|{}|{}", ocs::ascii_width("label:"), 300, value, 42);
   long_text.format("{}", std::string(ocs::OutputBuffer::FORMAT_CHUNK, 'c'));
   long_text.format("{}", std::string(ocs::OutputBuffer::FORMAT_CHUNK + 1, 'd'));
   CHECK(17, "a text longer than the stack chunk, exactly as long and one longer is formatted completely",
         long_text.view() == expected_long + std::string(ocs::OutputBuffer::FORMAT_CHUNK, 'c')
                             + std::string(ocs::OutputBuffer::FORMAT_CHUNK + 1, 'd'));
   CHECK(18, "append() refuses numbers, bool and enumerations at compile time, a char is accepted",
         !appendable<int> && !appendable<bool> && !appendable<uint32_t> && !appendable<double>
         && !appendable<std::byte> && appendable<char>);
}

/**
 * @brief stream() appends to the same text, in order, and keeps its formatting state
 *
 * @return nothing; CHECK records the results
 */
static void
test_stream() {
   ocs::OutputBuffer out;
   out.append("a");
   out.stream() << "b" << 12;
   out.append('c');
   out.stream() << std::fixed << std::setprecision(2) << 1.0;
   out.format("{}", 'd');
   out.stream() << 2.5;
   CHECK(8, "stream and buffer appends interleave in order", out.view() == "ab12c1.00d2.50");
   CHECK(9, "stream() is the same stream on every call", &out.stream() == &out.stream());

   ocs::OutputBuffer taken;
   taken.stream() << "first";
   const std::string first = taken.take();
   taken.stream() << "second";
   CHECK(10, "after take() the stream appends to the emptied buffer", first == "first" && taken.view() == "second");
}

/**
 * @brief take() hands the text over without a copy and empties the buffer; reserve() and clear()
 *
 * @return nothing; CHECK records the results
 */
static void
test_take() {
   ocs::OutputBuffer out(4096);
   out.append(1000, 'x');
   const char *data = out.view().data();
   std::string text = out.take();
   CHECK(11, "take() moves the text out: same storage, buffer empty afterwards",
         text.data() == data && text.size() == 1000 && out.empty());
   out.append("again");
   CHECK(12, "a buffer can be used again after take()", out.view() == "again" && text.size() == 1000);

   ocs::OutputBuffer reserved;
   reserved.reserve(1 << 20);
   const char *before = reserved.view().data();
   reserved.append((1 << 20) - 1, 'y');
   CHECK(13, "appending within the reserved size does not reallocate", reserved.view().data() == before);
   reserved.clear();
   const bool cleared = reserved.empty();
   reserved.append('z');
   CHECK(14, "clear() empties the buffer and keeps the capacity", cleared && reserved.view().data() == before);
}

/**
 * @brief write_to() writes the whole text to a file descriptor and reports failure
 *
 * @return nothing; CHECK records the results
 */
static void
test_write_to() {
   int fds[2];
   if (pipe(fds) != 0) {
      CHECK(15, "pipe() for the test", false);
      CHECK(16, "write to a closed descriptor fails", false);
      return;
   }
   ocs::OutputBuffer out;
   for (int i = 0; i < 1000; ++i) {
      out.format("line {}\n", i);
   }
   const bool written = out.write_to(fds[1]);
   close(fds[1]);
   std::string read_back;
   char chunk[4096];
   ssize_t n;
   while ((n = read(fds[0], chunk, sizeof(chunk))) > 0) {
      read_back.append(chunk, static_cast<size_t>(n));
   }
   close(fds[0]);
   CHECK(15, "the whole text arrives, and it stays in the buffer", written && read_back == out.view());

   errno = 0;
   const bool failed = !out.write_to(-1);
   CHECK(16, "write to an invalid descriptor fails with errno set", failed && errno == EBADF);
}

int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"OUTBUF-01", "append",
       "the append() overloads and indent() add exactly their text in the order they are called",
       {"append a string_view, a C string, a std::string, nullptr, a char, a repeated char, indents"},
       "the text is the concatenation, nullptr adds nothing",
       {}, {1, 2, 3}, test_append},
      {"OUTBUF-02", "format",
       "format() appends std::format's output; integers, chars and strings equal a default std::ostream",
       {"format padded fields as the plain views do", "format integers, a char and a string, stream the same",
        "compare {:g} with << for doubles", "format with a negative dynamic width",
        "format texts longer than, as long as and one longer than the stack chunk",
        "append an int, a bool, a double, an enumerator"},
       "outputs are identical; a throwing format leaves the text unchanged; append(int) does not compile",
       {}, {4, 5, 6, 7, 17, 18}, test_format},
      {"OUTBUF-03", "stream adapter",
       "the stream of stream() appends to the same text, in order, and keeps its formatting state",
       {"interleave buffer and stream writes", "set fixed/precision on the stream, write again", "take() then stream"},
       "the text is in call order, the state persists, the stream survives take()",
       {}, {8, 9, 10}, test_stream},
      {"OUTBUF-04", "take, reserve, clear",
       "take() moves the text out without a copy, reserve() prevents reallocation, clear() keeps the capacity",
       {"take() a 1000 byte text and compare the storage", "append within a reserved size", "clear and append"},
       "same storage, buffer empty and reusable, no reallocation",
       {}, {11, 12, 13, 14}, test_take},
      {"OUTBUF-05", "write_to",
       "write_to() writes the whole text to a descriptor and reports a failing write",
       {"write 1000 lines into a pipe and read them back", "write to descriptor -1"},
       "the text arrives complete; the invalid descriptor fails with EBADF",
       {}, {15, 16}, test_write_to},
   });
}
