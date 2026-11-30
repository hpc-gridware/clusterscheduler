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

/*
 * Module test of ocs_read_token() and ocs::uti::AfsToken (CS-3105). The token content is a secret in real use,
 * so no label prints it, here as there.
 */

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <utility>

#include "uti/sge_afsutil.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_module_test.h"

/** @brief The directory the test files are written to, created by main(). */
static std::string test_dir;

/** @brief Write a file.
 * @param path the file
 * @param content the bytes to write
 * @return true if the file was written completely
 */
static bool
write_file(const std::string &path, const std::string &content) {
   FILE *fp = fopen(path.c_str(), "w");
   if (fp == nullptr) {
      return false;
   }
   const bool ok = fwrite(content.data(), 1, content.size(), fp) == content.size();
   return fclose(fp) == 0 && ok;
}

/** @brief A token file is read completely, an empty file gives an empty token.
 * @param id the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_read(const int id) {
   const std::string path = test_dir + "/token";
   const std::string secret = "not a real token, 0123456789 abcdefghijklmnopqrstuvwxyz";
   bool ok = write_file(path, secret);
   const auto token = ocs_read_token(path.c_str());
   CHECK(id, "a token file is read -> token present with the same bytes",
         ok && token && strlen(token->c_str()) == secret.size() && secret == token->c_str());

   const std::string empty_path = test_dir + "/empty";
   ok = write_file(empty_path, "");
   const auto empty = ocs_read_token(empty_path.c_str());
   CHECK(id + 1, "an empty token file is read -> token present and empty, not nullopt",
         ok && empty && empty->c_str() != nullptr && empty->c_str()[0] == '\0');
}

/** @brief A file that cannot be stat'ed or read gives no token.
 * @param id the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_errors(const int id) {
   const std::string missing = test_dir + "/no_such_file";
   CHECK(id, "a file that does not exist -> nullopt", !ocs_read_token(missing.c_str()));
   // stat() and open() of a directory succeed, read() fails with EISDIR
   CHECK(id + 1, "a directory -> nullopt", !ocs_read_token(test_dir.c_str()));
}

/** @brief A move hands the buffer over, wipe() zeroes it.
 * @param id the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_move_and_wipe(const int id) {
   const std::string path = test_dir + "/token";
   auto token = ocs_read_token(path.c_str());
   const bool read = token.has_value() && token->c_str()[0] != '\0';
   const char *buffer = read ? token->c_str() : nullptr;

   ocs::uti::AfsToken moved{std::move(*token)};
   CHECK(id, "a moved token keeps the buffer, the source does not share it",
         read && moved.c_str() == buffer && token->c_str() != buffer);

   const size_t size = read ? strlen(moved.c_str()) + 1 : 0;
   moved.wipe();
   bool zero = read;
   for (size_t i = 0; i < size; i++) {
      zero = zero && moved.c_str()[i] == '\0';
   }
   CHECK(id + 1, "wipe() zeroes every byte of the buffer, the terminating '\\0' included", zero);
}

/** @brief Remove the test directory and the files in it. */
static void
cleanup() {
   for (const char *name : {"token", "empty"}) {
      unlink((test_dir + "/" + name).c_str());
   }
   rmdir(test_dir.c_str());
}

/** @brief Module test entry point for the AFS token handling (CS-3105).
 *
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 on success, 1 if any check failed, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_afsutil");

   char dir_template[] = "/tmp/test_uti_afsutil.XXXXXX";
   if (mkdtemp(dir_template) == nullptr) {
      fprintf(stderr, "cannot create a temporary directory: %s\n", strerror(errno));
      DRETURN(1);
   }
   test_dir = dir_template;

   const int ret = ocs::module_test::run(argc, argv, {
      {"AFS-01", "ocs_read_token() reads a token file (CS-3105)",
       "the token holds the bytes of the file; an empty file is an empty token, not a missing one",
       {"write a token file and read it", "write an empty file and read it"},
       "the first token equals the file content, the second is present and empty",
       {}, {1, 2}, [] { test_read(1); }},
      {"AFS-02", "ocs_read_token() reports a file it cannot read (CS-3105)",
       "a missing file and a directory give std::nullopt",
       {"read a file that does not exist", "read a directory"},
       "both reads give std::nullopt",
       {}, {3, 4}, [] { test_errors(3); }},
      {"AFS-03", "ocs::uti::AfsToken moves without a copy and wipes (CS-3105)",
       "a move hands the heap buffer over and leaves the source empty; wipe() zeroes the whole buffer",
       {"read the token file of AFS-01", "move the token", "wipe the moved token"},
       "the moved token has the same buffer, the source none, and the buffer is all zeros after wipe()",
       {}, {5, 6}, [] { test_move_and_wipe(5); }},
   });

   cleanup();
   DRETURN(ret);
}
