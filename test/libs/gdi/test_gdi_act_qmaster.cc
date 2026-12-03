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
 * @brief Module test of reading and writing the act_qmaster file (CS-3327)
 */

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "comm/commlib.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "ocs_module_test.h"

using ocs::gdi::ClientBase;

/** @brief Directory of this test run */
static std::filesystem::path dir;

/**
 * @brief Write a file in the test directory
 * @param name name of the file
 * @param content its content
 * @return the path of the file
 */
static std::string
write_file(const char *name, const std::string &content) {
   const std::filesystem::path path = dir / name;
   std::ofstream(path) << content;
   return path.string();
}

/**
 * @brief Read the qmaster name from a file
 * @param file path of the file
 * @param[out] err receives the reason on failure
 * @return the name, "<error>" on failure
 */
static std::string
read_name(const std::string &file, std::string &err) {
   char host[CL_MAXHOSTNAMELEN + 1] = "";
   char buffer[1024] = "";
   const int ret = ClientBase::get_qm_name(host, file.c_str(), buffer, sizeof(buffer));
   err = buffer;
   return ret == 0 ? host : "<error>";
}

/** @brief get_qm_name() with valid and invalid files */
static void
test_read() {
   std::string err;
   CHECK(1, "a name with white space around it is read",
         read_name(write_file("valid", " \n\thost1.example.com\nrest\n"), err) == "host1.example.com");
   CHECK(2, "a missing file is an error with a reason",
         read_name((dir / "missing").string(), err) == "<error>" && !err.empty());
   CHECK(3, "an empty file is an error with a reason",
         read_name(write_file("empty", ""), err) == "<error>" && err.find("zero length") != std::string::npos);
   CHECK(4, "a file with white space only is an error with a reason",
         read_name(write_file("blank", " \n\n"), err) == "<error>" && err.find("zero length") != std::string::npos);
   CHECK(5, "a name that is too long is an error with a reason",
         read_name(write_file("long", std::string(CL_MAXHOSTNAMELEN, 'h') + "\n"), err) == "<error>" &&
         err.find("exceeds") != std::string::npos);
}

/** @brief write_qm_name() replaces the content and leaves no temporary file */
static void
test_write() {
   std::string err;
   const std::string file = (dir / "act_qmaster").string();
   CHECK(10, "a new file is written",
         ClientBase::write_qm_name("host1", file.c_str(), nullptr, 0) == 0 && read_name(file, err) == "host1");

   // an open file keeps the old content: the file is replaced, not truncated
   std::ifstream old(file);
   CHECK(11, "an existing file is replaced",
         ClientBase::write_qm_name("host2", file.c_str(), nullptr, 0) == 0 && read_name(file, err) == "host2");
   std::string line;
   std::getline(old, line);
   CHECK(12, "a reader that has opened the file before still reads the old name", line == "host1");

   const std::filesystem::path link = dir / "link";
   std::filesystem::create_symlink(file, link);
   CHECK(13, "a symbolic link stays a link and its target gets the new name",
         ClientBase::write_qm_name("host3", link.c_str(), nullptr, 0) == 0 &&
         std::filesystem::is_symlink(link) && read_name(file, err) == "host3");

   char buffer[1024] = "";
   CHECK(14, "a directory that does not exist is an error with a reason",
         ClientBase::write_qm_name("host4", (dir / "no" / "file").c_str(), buffer, sizeof(buffer)) == -1 &&
         strlen(buffer) > 0);

   bool leftover = false;
   for (const auto &entry : std::filesystem::directory_iterator(dir)) {
      leftover = leftover || entry.path().filename().string().find(".tmp.") != std::string::npos;
   }
   CHECK(15, "no temporary file is left", !leftover);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   char name[] = "/tmp/test_gdi_act_qmaster.XXXXXX";
   if (mkdtemp(name) == nullptr) {
      perror("mkdtemp");
      return 1;
   }
   dir = name;
   const int ret = ocs::module_test::run(argc, argv, {
      {"ACTQMASTER-01", "reading the file (CS-3327)",
       "get_qm_name() returns the host name or an error with a reason",
       {"read a file with a name", "read a missing, an empty, a blank file and one with a name that is too long"},
       "only the valid file gives a name, every other one an error text",
       {}, {1, 2, 3, 4, 5}, test_read},
      {"ACTQMASTER-02", "writing the file (CS-3327)",
       "write_qm_name() replaces the file in one step",
       {"write a new and an existing file", "write through a symbolic link", "write into a missing directory"},
       "readers see the old or the new name, links stay, no temporary file is left",
       {}, {10, 11, 12, 13, 14, 15}, test_write},
   });
   std::filesystem::remove_all(dir);
   return ret;
}
