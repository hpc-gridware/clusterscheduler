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

/**
 * @file
 * @brief Module test for sge_gettext_() with message id output (CS-2361).
 *
 * sge_gettext_() prefixes a message with "[id] " when message id output is
 * enabled. The buffer was sized for the longest positive id, "[99999] ", but
 * the guard that adds the prefix (msg_id <= 99999) also admits negative ids,
 * whose prefix is up to 14 bytes long -- a heap overflow. Under ASAN the old
 * code is reported; without ASAN the overrun stays inside the malloc slack and
 * the test only checks the complete result.
 *
 * The prefixed messages are cached per message id (CS-3491): the same id gives
 * the same string at the same address, also after the cache has grown, and an
 * id that comes with another text than the cached one gets that text without a
 * prefix while the cache entry stays as it was.
 *
 * Message ids only exist where gettext support is compiled in
 * (__SGE_COMPILE_WITH_GETTEXT__, Linux and Solaris); elsewhere the test passes
 * as skipped, because the testsuite runs it on every suited host.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <clocale>
#include <string>
#include <thread>

#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"

#if defined(__SGE_COMPILE_WITH_GETTEXT__)
/**
 * @brief Check the prefixed message for one message id.
 *
 * @param msg_id   message id handed to sge_gettext_()
 * @param msg_str  message, must contain a space to get a prefix
 * @return true if the result is "[msg_id] msg_str"
 */
static bool
check_prefix(int msg_id, const char *msg_str) {
   const std::string expected = "[" + std::to_string(msg_id) + "] " + msg_str;
   const char *result = sge_gettext_(msg_id, msg_str);
   const bool ok = result != nullptr && expected == result;
   printf("%s  sge_gettext_(%d): got \"%s\", expected \"%s\"\n", ok ? "ok   " : "FAIL ",
          msg_id, result != nullptr ? result : "(null)", expected.c_str());
   return ok;
}

/**
 * @brief Check the per-thread message id flag behind sge_get_message_id_output().
 *
 * Message ids are enabled, but not for every message (SGE_ENABLE_MSG_ID=1), so
 * the flag of the calling thread decides. Only the thread that created the
 * thread specific key has a flag; another thread has none and must get 0
 * instead of a null pointer being read.
 *
 * @return true if all checks passed
 */
static bool
check_thread_flag() {
   bool ret = true;

   const int initial = sge_get_message_id_output();
   bool ok = initial == 0;
   printf("%s  flag of the main thread starts at 0, got %d\n", ok ? "ok   " : "FAIL ", initial);
   ret = ok && ret;

   sge_set_message_id_output(1);
   const int set = sge_get_message_id_output();
   ok = set == 1;
   printf("%s  flag set to 1 is returned, got %d\n", ok ? "ok   " : "FAIL ", set);
   ret = ok && ret;

   int other = -1;
   std::thread([&other] { other = sge_get_message_id_output(); }).join();
   ok = other == 0;
   printf("%s  thread without a flag gets 0, got %d\n", ok ? "ok   " : "FAIL ", other);
   ret = ok && ret;

   return ret;
}

/**
 * @brief Check the message id cache behind sge_gettext_().
 *
 * Message id output must be enabled for every message. The ids used here are
 * not used by the other checks of this test.
 *
 * @return true if all checks passed
 */
static bool
check_cache() {
   bool ret = true;

   // the same id twice gives the same string at the same address
   const char *first = sge_gettext_(4800, "cached message");
   const char *again = sge_gettext_(4800, "cached message");
   bool ok = first != nullptr && first == again && strcmp(first, "[4800] cached message") == 0;
   printf("%s  same id twice: same pointer and text, got \"%s\"\n", ok ? "ok   " : "FAIL ",
          again != nullptr ? again : "(null)");
   ret = ok && ret;

   // two ids give their own texts
   const char *one = sge_gettext_(4801, "text one");
   const char *two = sge_gettext_(4802, "text two");
   ok = one != nullptr && two != nullptr && one != two &&
        strcmp(one, "[4801] text one") == 0 && strcmp(two, "[4802] text two") == 0;
   printf("%s  two ids: own texts, got \"%s\" and \"%s\"\n", ok ? "ok   " : "FAIL ",
          one != nullptr ? one : "(null)", two != nullptr ? two : "(null)");
   ret = ok && ret;

   // a duplicate id with another text gets that text (translated, here untranslated) without a prefix
   const char *other_text = "another cached message";
   const char *duplicate = sge_gettext_(4800, other_text);
   ok = duplicate != nullptr && strcmp(duplicate, other_text) == 0;
   printf("%s  duplicate id with another text: no prefix, got \"%s\"\n", ok ? "ok   " : "FAIL ",
          duplicate != nullptr ? duplicate : "(null)");
   ret = ok && ret;

   // the duplicate left the cached entry as it was
   const char *after_duplicate = sge_gettext_(4800, "cached message");
   ok = after_duplicate == first;
   printf("%s  duplicate id did not change the cached entry\n", ok ? "ok   " : "FAIL ");
   ret = ok && ret;

   // the cache grows and rehashes, the strings handed out keep their address and text
   bool grown_ok = true;
   for (int id = 20000; id < 25000; id++) {
      const char *result = sge_gettext_(id, "a b");
      grown_ok = result != nullptr && grown_ok;
   }
   // "[4801] text one" and "[4802] text two" fit into the small string buffer of std::string, so an entry
   // stored by value would move them with a rehash and the pointers would change
   const char *after_growth = sge_gettext_(4800, "cached message");
   const char *one_after_growth = sge_gettext_(4801, "text one");
   const char *two_after_growth = sge_gettext_(4802, "text two");
   ok = grown_ok && after_growth == first && one_after_growth == one && two_after_growth == two &&
        strcmp(first, "[4800] cached message") == 0 && strcmp(one, "[4801] text one") == 0 &&
        strcmp(two, "[4802] text two") == 0;
   printf("%s  after 5000 more ids: same pointers and texts\n", ok ? "ok   " : "FAIL ");
   ret = ok && ret;

   return ret;
}

#endif

/**
 * @brief Enable message id output and check sge_gettext_() for several ids and its message id cache.
 *
 * @param argc  unused
 * @param argv  unused
 * @return EXIT_SUCCESS if all checks passed or the test does not apply,
 *         EXIT_FAILURE otherwise
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_language");
#if !defined(__SGE_COMPILE_WITH_GETTEXT__)
   printf("skipped: built without gettext support, there are no message ids\n");
   DRETURN(EXIT_SUCCESS);
#else
   bool ret = true;

   // sge_init_languagefunc() needs at least setlocale(); without a gettext
   // function sge_gettext__() returns the message untranslated. The catalog
   // directory does not exist, which only means no translation is found.
   // SGE_ENABLE_MSG_ID=1 enables message ids; whether a message gets its id
   // is decided by the flag of the calling thread.
   sge_init_language_func(nullptr, setlocale, nullptr, nullptr);
   setenv("SGE_ENABLE_MSG_ID", "1", 1);
   char package[] = "gridengine";
   char locale_dir[] = "/nonexistent";
   sge_init_languagefunc(package, locale_dir);
   ret = check_thread_flag() && ret;

   // SGE_ENABLE_MSG_ID=2 adds the message id to every message, in every thread;
   // it cannot be switched off again, so it comes after the flag checks.
   sge_set_message_id_output(0);
   setenv("SGE_ENABLE_MSG_ID", "2", 1);
   sge_init_languagefunc(package, locale_dir);
   int other = -1;
   std::thread([&other] { other = sge_get_message_id_output(); }).join();
   const bool every = other == 1 && sge_get_message_id_output() == 1;
   printf("%s  SGE_ENABLE_MSG_ID=2 enables message ids in every thread\n", every ? "ok   " : "FAIL ");
   ret = every && ret;
   if (sge_get_message_id_output() == 0) {
      printf("FAIL  message id output could not be enabled\n");
      DRETURN(EXIT_FAILURE);
   }

   // the short message makes the buffer small, so a too long prefix overruns it
   ret = check_prefix(4711, "a b") && ret;
   ret = check_prefix(99999, "a b") && ret;
   ret = check_prefix(-1, "a b") && ret;
   ret = check_prefix(-99999, "a b") && ret;
   ret = check_prefix(INT_MIN, "a b") && ret;

   // ids above 99999 get no prefix
   const char *result = sge_gettext_(100000, "a b");
   const bool ok = result != nullptr && strcmp(result, "a b") == 0;
   printf("%s  sge_gettext_(100000): no prefix\n", ok ? "ok   " : "FAIL ");
   ret = ok && ret;

   ret = check_cache() && ret;

   printf("\n%s\n", ret ? "PASS" : "FAIL");
   DRETURN(ret ? EXIT_SUCCESS : EXIT_FAILURE);
#endif
}
