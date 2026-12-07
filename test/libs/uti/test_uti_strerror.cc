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
 * @brief Module test of ocs_strerror() and ocs_strerror_r(), the thread-safe replacement for strerror() (CS-3405)
 */

#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "uti/ocs_strerror.h"
#include "uti/sge_dstring.h"

#include "ocs_module_test.h"

namespace {

   /** @brief An error number that no platform describes */
   constexpr int UNKNOWN_ERRNO = 123456;

   /**
    * @brief Tell whether a text names a number
    * @param text the text to search
    * @param number the number to find in decimal
    * @return true if @p text contains @p number
    */
   bool
   names_number(const char *text, const int number) {
      return text != nullptr && strstr(text, std::to_string(number).c_str()) != nullptr;
   }

   /** @brief A known error number gives its text, errno stays as it was */
   void
   test_known() {
      errno = EBADF;
      const char *text = ocs_strerror(ENOENT);
      CHECK(1, "ocs_strerror(ENOENT) is \"No such file or directory\"",
            text != nullptr && strcmp(text, "No such file or directory") == 0);
      CHECK(2, "ocs_strerror() leaves errno unchanged", errno == EBADF);

      char buffer[256];
      errno = EBADF;
      const char *text_r = ocs_strerror_r(EACCES, buffer, sizeof(buffer));
      CHECK(3, "ocs_strerror_r(EACCES) is \"Permission denied\"",
            text_r != nullptr && strcmp(text_r, "Permission denied") == 0);
      CHECK(4, "ocs_strerror_r() leaves errno unchanged", errno == EBADF);

      DSTRING_STATIC(dstr, 256);
      const char *copy = sge_strerror(ENOENT, &dstr);
      CHECK(5, "sge_strerror(ENOENT) copies the same text into the dstring",
            copy != nullptr && strcmp(copy, "No such file or directory") == 0);
   }

   /** @brief An unknown error number gives a text that names it, a short buffer is truncated */
   void
   test_unknown() {
      errno = EBADF;
      const char *text = ocs_strerror(UNKNOWN_ERRNO);
      CHECK(10, "ocs_strerror() of an unknown number names the number", names_number(text, UNKNOWN_ERRNO));
      CHECK(11, "ocs_strerror() of an unknown number leaves errno unchanged", errno == EBADF);

      char small[8];
      memset(small, 'x', sizeof(small));
      // an unknown number is written into the buffer on every platform, so the truncation is exercised
      const char *truncated = ocs_strerror_r(UNKNOWN_ERRNO, small, sizeof(small));
      CHECK(12, "ocs_strerror_r() with a short buffer truncates the text into it and terminates it",
            truncated == small && small[0] != '\0' && memchr(small, '\0', sizeof(small)) != nullptr);

      char none[1] = {'x'};
      CHECK(13, "ocs_strerror_r() with size 0 or no buffer gives \"\"",
            strcmp(ocs_strerror_r(ENOENT, none, 0), "") == 0 && none[0] == 'x' &&
            strcmp(ocs_strerror_r(ENOENT, nullptr, 16), "") == 0);
   }

   /** @brief OCS_STRERROR_SLOTS results can be used together, as in one printf-style call */
   void
   test_slots() {
      std::vector<const char *> texts;
      for (size_t i = 0; i < OCS_STRERROR_SLOTS; ++i) {
         texts.push_back(ocs_strerror(UNKNOWN_ERRNO + static_cast<int>(i)));
      }
      bool all_own = true;
      for (size_t i = 0; i < OCS_STRERROR_SLOTS; ++i) {
         all_own = all_own && names_number(texts[i], UNKNOWN_ERRNO + static_cast<int>(i));
      }
      CHECK(20, "each of OCS_STRERROR_SLOTS results keeps its own number", all_own);
   }

   /** @brief Two threads that describe different numbers at the same time never see the other one's text */
   void
   test_threads() {
      constexpr int rounds = 20000;
      std::atomic<int> wrong{0};
      std::atomic<bool> go{false};

      auto worker = [&](const int errnum) {
         while (!go.load()) {
            std::this_thread::yield();
         }
         for (int i = 0; i < rounds; ++i) {
            if (!names_number(ocs_strerror(errnum), errnum)) {
               ++wrong;
            }
         }
      };
      std::thread first(worker, UNKNOWN_ERRNO + 100);
      std::thread second(worker, UNKNOWN_ERRNO + 200);
      go = true;
      first.join();
      second.join();
      CHECK(30, "two threads always get the text of their own number", wrong.load() == 0);
   }

}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"STRERROR-01", "known error number (CS-3405)",
       "ocs_strerror(), ocs_strerror_r() and sge_strerror() give the text of a known error number",
       {"describe ENOENT and EACCES with errno set to EBADF", "copy the text of ENOENT into a dstring"},
       "the texts are the ones of the C library, errno is still EBADF",
       {}, {1, 2, 3, 4, 5}, test_known},
      {"STRERROR-02", "unknown error number and short buffer (CS-3405)",
       "a number without a text is named in the result, a short buffer is never overrun",
       {"describe 123456", "describe 123456 into an 8-byte buffer", "pass size 0 and no buffer"},
       "the text names 123456, the short text is terminated, size 0 and no buffer give \"\"",
       {}, {10, 11, 12, 13}, test_unknown},
      {"STRERROR-03", "results used together (CS-3405)",
       "the results of OCS_STRERROR_SLOTS calls stay valid together, as arguments of one printf call",
       {"describe OCS_STRERROR_SLOTS unknown numbers and keep all results"},
       "each result names its own number",
       {}, {20}, test_slots},
      {"STRERROR-04", "two threads (CS-3405)",
       "the text is kept per thread, so a second thread cannot overwrite it",
       {"two threads describe a different unknown number 20000 times each, at the same time"},
       "no thread ever reads a text with the other thread's number",
       {}, {30}, test_threads},
   });
}
