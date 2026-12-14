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
 * @brief Module test of a field writer of the flatfile spooling that fails (CS-3229)
 *
 * A field writer could not report an error: "failed" and "nothing written" were the same return value, the field
 * was left out and the object written without it. Since CS-3229 a writer returns OCS_SPOOL_WRITE_FAILED, the write
 * of the object or list fails with a message that names the field, and an existing spool file is kept (CS-3217).
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <unistd.h>

#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_component.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "spool/flatfile/ocs_spool_fields.h"
#include "spool/flatfile/sge_flatfile.h"
#include "spool/flatfile/sge_flatfile_obj.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

namespace {

   /** @brief The reason the failing writer gives, to be found in the answer list */
   constexpr const char *WRITER_REASON = "the test writer refuses its field";

   /**
    * @brief A field writer that fails, as a writer with an error does since CS-3229
    * @param ep the element, unused
    * @param nm the field, unused
    * @param buffer receives nothing
    * @param alp receives the reason
    * @return #OCS_SPOOL_WRITE_FAILED
    */
   int
   failing_writer([[maybe_unused]] const ocs::tom::ElementData *ep, [[maybe_unused]] const int nm,
                  [[maybe_unused]] std::string &buffer, ocs::tom::ListPtr<ocs::tom::AN> *alp) {
      answer_list_add(alp, WRITER_REASON, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      return OCS_SPOOL_WRITE_FAILED;
   }

   /**
    * @brief A field writer whose field has no value
    * @param ep the element, unused
    * @param nm the field, unused
    * @param buffer receives nothing
    * @param alp unused
    * @return #OCS_SPOOL_WRITE_EMPTY
    */
   int
   empty_writer([[maybe_unused]] const ocs::tom::ElementData *ep, [[maybe_unused]] const int nm,
                [[maybe_unused]] std::string &buffer, [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alp) {
      return OCS_SPOOL_WRITE_EMPTY;
   }

   /** @brief The rows of a user set: name, and the type rendered by a writer that fails */
   spooling_field failing_type_fields[] = {
      {US_name, 7, "name", false, nullptr, false, nullptr, nullptr, nullptr, &ocs_spool_ops<US_name>},
      {US_type, 7, "type", false, nullptr, false, nullptr, nullptr, failing_writer, &ocs_spool_ops<US_type>},
      {NoName, 0, nullptr, false, nullptr, false, nullptr, nullptr, nullptr, nullptr}
   };

   /** @brief The rows of a user set: name, and the type rendered by a writer that has nothing to write */
   spooling_field empty_type_fields[] = {
      {US_name, 7, "name", false, nullptr, false, nullptr, nullptr, nullptr, &ocs_spool_ops<US_name>},
      {US_type, 7, "type", false, nullptr, false, nullptr, nullptr, empty_writer, &ocs_spool_ops<US_type>},
      {NoName, 0, nullptr, false, nullptr, false, nullptr, nullptr, nullptr, nullptr}
   };

   /** @brief The rows of a user set entry, its name rendered by a writer that fails */
   spooling_field failing_entry_fields[] = {
      {UE_name, 0, nullptr, false, nullptr, false, nullptr, nullptr, failing_writer, &ocs_spool_ops<UE_name>},
      {NoName, 0, nullptr, false, nullptr, false, nullptr, nullptr, nullptr, nullptr}
   };

   /** @brief The rows of a user set: name, and the entries whose writer fails */
   spooling_field failing_entries_fields[] = {
      {US_name, 7, "name", false, nullptr, false, nullptr, nullptr, nullptr, &ocs_spool_ops<US_name>},
      {US_entries, 7, "entries", false, failing_entry_fields, false, nullptr, nullptr, nullptr,
       &ocs_spool_ops<US_entries>},
      {NoName, 0, nullptr, false, nullptr, false, nullptr, nullptr, nullptr, nullptr}
   };

   /**
    * @brief A user set with one entry
    * @param name the name of the user set
    * @return the user set
    */
   ocs::tom::ElementPtr<ocs::tom::US>
   make_userset(const char *name) {
      auto us = ocs::tom::ElementPtr<ocs::tom::US>::create();
      us->set<US_name>(name);
      us->set<US_type>(1);
      auto entries = ocs::tom::ListPtr<ocs::tom::UE>::create("entries");
      entries->emplace_back<UE_name>("user1");
      us->set<US_entries>(std::move(entries));
      return us;
   }

   /**
    * @brief Whether an answer list holds a message containing a text
    * @param alp the answer list
    * @param text the text
    * @return true if one message contains @p text
    */
   bool
   has_message(const ocs::tom::ListPtr<ocs::tom::AN> &alp, const char *text) {
      if (!alp) {
         return false;
      }
      for (const auto aep : *alp) {
         const char *msg = aep.get<AN_text>();
         if (msg != nullptr && strstr(msg, text) != nullptr) {
            return true;
         }
      }
      return false;
   }

   /**
    * @brief The content of a file
    * @param path the file
    * @return the content, empty if the file cannot be read
    */
   std::string
   file_content(const std::string &path) {
      std::string content;
      FILE *fp = fopen(path.c_str(), "r");
      if (fp != nullptr) {
         char buf[256];
         size_t n;
         while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
            content.append(buf, n);
         }
         fclose(fp);
      }
      return content;
   }

   /** @brief A spool file of a user set as the classic spooling writes it, removed at the end of the scope */
   struct SpoolFile {
      std::string path;   ///< the file

      /** @brief Write the user set with the real field table */
      SpoolFile() {
         char name[] = "/tmp/test_spool_ff_write_error_XXXXXX";
         const int fd = mkstemp(name);
         if (fd >= 0) {
            close(fd);
            path = name;
            ocs::tom::ListPtr<ocs::tom::AN> alp;
            const auto us = make_userset("good");
            if (!spool_flatfile_write_object(&alp, us.get(), false, US_fields, &qconf_sfi, SP_DEST_SPOOL,
                                             SP_FORM_ASCII, path.c_str(), false)) {
               path.clear();
            }
         }
      }

      /** @brief Remove the file */
      ~SpoolFile() {
         if (!path.empty()) {
            unlink(path.c_str());
         }
      }
   };

   /** @brief An object whose field writer fails is not written, the old spool file stays */
   void
   test_object() {
      const SpoolFile file;
      const std::string before = file_content(file.path);
      CHECK(1, "a spool file of the user set exists", !file.path.empty() && !before.empty());

      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto us = make_userset("bad");
      const auto result = spool_flatfile_write_object(&alp, us.get(), false, failing_type_fields, &qconf_sfi,
                                                      SP_DEST_SPOOL, SP_FORM_ASCII, file.path.c_str(), false);
      CHECK(2, "the write of the object fails", !result.has_value());
      CHECK(3, "the answer list holds an error", answer_list_has_error(&alp));
      CHECK(4, "the answer list names the field", has_message(alp, "\"type\""));
      CHECK(5, "the answer list holds the reason of the writer", has_message(alp, WRITER_REASON));
      CHECK(6, "the spool file is unchanged", file_content(file.path) == before);
   }

   /** @brief A list whose field writer fails is not written, the old spool file stays */
   void
   test_list() {
      const SpoolFile file;
      const std::string before = file_content(file.path);

      auto list = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");
      list->push_back(make_userset("bad1"));
      list->push_back(make_userset("bad2"));
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto result = spool_flatfile_write_list(&alp, list.get(), failing_type_fields, &qconf_sfi,
                                                    SP_DEST_SPOOL, SP_FORM_ASCII, file.path.c_str(), false);
      CHECK(10, "the write of the list fails", !result.has_value());
      CHECK(11, "the answer list names the field", has_message(alp, "\"type\""));
      CHECK(12, "the spool file is unchanged", file_content(file.path) == before);
   }

   /** @brief A sublist whose field writer fails fails the object; it was left out before */
   void
   test_sublist() {
      const SpoolFile file;
      const std::string before = file_content(file.path);

      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto us = make_userset("bad");
      const auto result = spool_flatfile_write_object(&alp, us.get(), false, failing_entries_fields, &qconf_sfi,
                                                      SP_DEST_SPOOL, SP_FORM_ASCII, file.path.c_str(), false);
      CHECK(20, "the write of the object fails", !result.has_value());
      CHECK(21, "the answer list names the list field", has_message(alp, "\"entries\""));
      CHECK(22, "the spool file is unchanged", file_content(file.path) == before);
   }

   /** @brief Into a stream, as `qconf` writes: nothing is appended for an object that fails */
   void
   test_stream() {
      ocs::OutputBuffer out;
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto us = make_userset("bad");
      const auto result = spool_flatfile_write_object(&alp, us.get(), false, failing_type_fields, &qconf_sfi,
                                                      SP_DEST_STREAM, SP_FORM_ASCII, nullptr, false, nullptr, &out);
      CHECK(30, "the write into the stream fails", !result.has_value());
      CHECK(31, "nothing is appended to the stream", out.view().empty());
      CHECK(32, "the answer list names the field", has_message(alp, "\"type\""));
   }

   /** @brief A writer that has nothing to write writes no value, the object is written */
   void
   test_empty() {
      ocs::OutputBuffer out;
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto us = make_userset("plain");
      const auto result = spool_flatfile_write_object(&alp, us.get(), false, empty_type_fields, &qconf_sfi,
                                                      SP_DEST_STREAM, SP_FORM_ASCII, nullptr, false, nullptr, &out);
      const std::string text{out.view()};
      CHECK(40, "the object is written", result.has_value() && !answer_list_has_error(&alp));
      // qconf_sfi shows empty fields: the field's name is written, without a value
      const size_t type_pos = text.find("type");
      const size_t line_end = text.find('\n', type_pos);
      const bool type_without_value =
         type_pos != std::string::npos &&
         text.substr(type_pos + 4, line_end - type_pos - 4).find_first_not_of(' ') == std::string::npos;
      CHECK(41, "the name is written, the empty field has no value",
            text.find("plain") != std::string::npos && type_without_value);
   }

}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();
   return ocs::module_test::run(argc, argv, {
      {"FFW-01", "object with a failing field writer (CS-3229)",
       "a user set whose type field writer fails, written over an existing spool file",
       {"write the user set to the spool file of another user set"},
       "the write fails, the answer list names the field and holds the writer's reason, the file is unchanged",
       {}, {1, 2, 3, 4, 5, 6}, test_object},
      {"FFW-02", "list with a failing field writer (CS-3229)",
       "two user sets whose type field writer fails, written as a list over an existing spool file",
       {"write the list to the spool file"},
       "the write fails, the answer list names the field, the file is unchanged",
       {}, {10, 11, 12}, test_list},
      {"FFW-03", "sublist with a failing field writer (CS-3229)",
       "a user set whose entries are written by a field writer that fails",
       {"write the user set to an existing spool file"},
       "the write fails instead of leaving the entries out, the answer list names the list field, "
       "the file is unchanged",
       {}, {20, 21, 22}, test_sublist},
      {"FFW-04", "failing field writer into a stream (CS-3229)",
       "the qconf path: a user set written into an output buffer",
       {"write the user set with a failing type writer into the buffer"},
       "the write fails, nothing is appended, the answer list names the field",
       {}, {30, 31, 32}, test_stream},
      {"FFW-05", "field writer without a value",
       "a user set whose type writer has nothing to write",
       {"write the user set into an output buffer"},
       "the object is written without an error, the field without a value",
       {}, {40, 41}, test_empty},
   });
}
