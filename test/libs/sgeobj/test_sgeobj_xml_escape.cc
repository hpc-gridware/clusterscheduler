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

#include <sstream>
#include <string>

#include "sgeobj/ocs_EscapedString.h"
#include "sgeobj/ocs_object_xml.h"
#include "sgeobj/tom/ocs_tom_all.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

/**
 * @brief Escape a string with ocs::xml_escaped()
 *
 * ocs_xml_escape_append() and streaming an ocs::EscapedString must give the same text, a
 * difference is returned as the result to make the check fail.
 *
 * @param text the text to escape
 * @return the escaped text
 */
static std::string
escaped(const char *text) {
   const std::string result = ocs::xml_escaped(text);

   std::string result_append;
   ocs_xml_escape_append(result_append, text);

   std::ostringstream stream;
   stream << ocs::EscapedString(text);

   if (result_append != result || stream.str() != result) {
      return "ocs_xml_escape_append() gives \"" + result_append + "\", EscapedString \"" + stream.str() +
             "\", xml_escaped() \"" + result + "\"";
   }
   return result;
}

/**
 * @brief Check the escaped form of a text and log it on failure
 * @param id the CHECK id
 * @param label what is checked
 * @param text the text to escape
 * @param expected the expected escaped text
 */
static void
check_escaped(int id, const char *label, const char *text, const char *expected) {
   const std::string result = escaped(text);
   if (result != expected) {
      printf("   got \"%s\", expected \"%s\"\n", result.c_str(), expected);
   }
   CHECK(id, label, result == expected);
}

// ---------------------------------------------------------------------------

static void
test_xml_escape_valid() {
   check_escaped(1, "plain ASCII text is unchanged", "sleep 120", "sleep 120");
   check_escaped(2, "the XML special characters become entities", "<a & 'b' \"c\">",
                 "&lt;a &amp; &apos;b&apos; &quot;c&quot;&gt;");
   check_escaped(3, "tab, newline and carriage return are unchanged", "a\tb\nc\rd",
                 "a\tb\nc\rd");
   check_escaped(4, "valid UTF-8 of 2, 3 and 4 bytes is unchanged",
                 "\xC3\xA4 \xE2\x82\xAC \xF0\x9F\x98\x80",
                 "\xC3\xA4 \xE2\x82\xAC \xF0\x9F\x98\x80");
   check_escaped(5, "DEL is unchanged", "a\x7F" "b", "a\x7F" "b");

   std::string buffer = "kept";
   CHECK(6, "nullptr is not escaped", !ocs_xml_escape_append(buffer, nullptr) && buffer == "kept");

   // T7: the escaped text is appended, as sge_dstring_append() appended it
   std::string appended = "a";
   CHECK(7, "the escaped text is appended", ocs_xml_escape_append(appended, "<") && appended == "a&lt;");
}

static void
test_xml_escape_invalid() {
   check_escaped(11, "0xFF of QRSH_COMMAND becomes &#xFF;", "sleep\xFF" "120", "sleep&#xFF;120");
   check_escaped(12, "control characters become &#xFFFD;", "a\x01" "b\x1F" "c\x1B",
                 "a&#xFFFD;b&#xFFFD;c&#xFFFD;");
   check_escaped(13, "an overlong sequence becomes one reference per byte", "\xC0\xAF",
                 "&#xC0;&#xAF;");
   check_escaped(14, "a surrogate becomes one reference per byte", "\xED\xA0\x80",
                 "&#xED;&#xA0;&#x80;");
   check_escaped(15, "a truncated sequence at the end becomes references", "a\xE2\x82",
                 "a&#xE2;&#x82;");
   check_escaped(16, "a truncated sequence before ASCII becomes references", "\xE2\x82" "a",
                 "&#xE2;&#x82;a");
   check_escaped(17, "a code point above U+10FFFF becomes references", "\xF4\x90\x80\x80",
                 "&#xF4;&#x90;&#x80;&#x80;");
   check_escaped(18, "a lone continuation byte becomes a reference", "\x80", "&#x80;");
   check_escaped(19, "U+FFFE and U+FFFF become &#xFFFD;", "\xEF\xBF\xBE\xEF\xBF\xBF",
                 "&#xFFFD;&#xFFFD;");
   check_escaped(20, "U+FFFD itself is unchanged", "\xEF\xBF\xBD", "\xEF\xBF\xBD");
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
/**
 * @brief The name of the first element nested in an element of an XML text
 *
 * @param xml the XML text
 * @param name the name of the element
 * @return the name of its first nested element, "" if there is none
 */
static std::string
first_nested_name(const std::string &xml, const std::string &name) {
   const size_t start = xml.find("<" + name + ">");
   if (start == std::string::npos) {
      return "";
   }
   const size_t open = xml.find('<', start + name.size() + 2);
   if (open == std::string::npos || xml[open + 1] == '/') {
      return "";
   }
   const size_t end = xml.find_first_of("> ", open);
   return xml.substr(open + 1, end - open - 1);
}

/**
 * @brief Check the name of the entries of a list in an XML text
 *
 * @param id the check id
 * @param label what the check checks
 * @param xml the XML text
 * @param field the list field
 * @param expected the expected name of its entries
 */
static void
check_entry_name(int id, const char *label, const std::string &xml, const char *field,
                 const char *expected) {
   const std::string name = first_nested_name(xml, field);
   if (name != expected) {
      printf("   %s: got entries named \"%s\", expected \"%s\"\n", field, name.c_str(), expected);
   }
   CHECK(id, label, name == expected);
}

/**
 * @brief The XML output of a job whose lists have the names qrsh, qalter and qsub give them
 *
 * @return the XML output of the job
 */
static std::string
job_with_named_lists_xml() {
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(1);

   // qrsh creates the list as stdout_path_list, qsub as path_list
   auto stdout_list = ocs::tom::ListPtr<ocs::tom::PN>::create("stdout_path_list");
   auto path = ocs::tom::ElementPtr<ocs::tom::PN>::create();
   path->set<PN_path>("/dev/null");
   stdout_list->push_back(std::move(path));
   job->set<JB_stdout_path_list>(std::move(stdout_list));

   // qalter -v writes the list without a name, qsub as job_sublist
   auto env_list = ocs::tom::ListPtr<ocs::tom::VA>::create(nullptr);
   auto variable = ocs::tom::ElementPtr<ocs::tom::VA>::create();
   variable->set<VA_variable>("XML_A");
   variable->set<VA_value>("1");
   env_list->push_back(std::move(variable));
   job->set<JB_env_list>(std::move(env_list));

   // qsub without -M creates the list without a name, qsub -M as mail_list
   auto mail_list = ocs::tom::ListPtr<ocs::tom::MR>::create(nullptr);
   auto recipient = ocs::tom::ElementPtr<ocs::tom::MR>::create();
   recipient->set<MR_user>("user");
   mail_list->push_back(std::move(recipient));
   job->set<JB_mail_list>(std::move(mail_list));

   // qalter -hold_jid creates the list as requested_jid_list, qsub without a name
   auto request_list = ocs::tom::ListPtr<ocs::tom::JRE>::create("requested_jid_list");
   auto request = ocs::tom::ElementPtr<ocs::tom::JRE>::create();
   request->set<JRE_job_name>("2");
   request_list->push_back(std::move(request));
   job->set<JB_jid_request_list>(std::move(request_list));

   // a list field without an entry name of its own
   auto args_list = ocs::tom::ListPtr<ocs::tom::ST>::create("job_args");
   auto arg = ocs::tom::ElementPtr<ocs::tom::ST>::create();
   arg->set<ST_name>("600");
   args_list->push_back(std::move(arg));
   job->set<JB_job_args>(std::move(args_list));

   std::ostringstream stream;
   lWriteElemXMLTo(*job, stream);
   return stream.str();
}

static void
test_xml_list_entry_names() {
   const std::string xml = job_with_named_lists_xml();

   check_entry_name(21, "stdout_path_list of qrsh becomes path_list", xml, "JB_stdout_path_list",
                    "path_list");
   check_entry_name(22, "the unnamed environment of qalter becomes job_sublist", xml,
                    "JB_env_list", "job_sublist");
   check_entry_name(23, "the unnamed mail list of qsub without -M becomes mail_list", xml,
                    "JB_mail_list", "mail_list");
   check_entry_name(24, "requested_jid_list of qalter becomes element", xml,
                    "JB_jid_request_list", "element");
   check_entry_name(25, "a list field without an entry name of its own writes element", xml,
                    "JB_job_args", "element");
}

// ---------------------------------------------------------------------------

int main(int argc, char *argv[]) {
   ocs::module_test::install_gcs_model();

   return ocs::module_test::run(argc, argv, {
      {"XMLESC-01", "XML escaping of valid text (CS-1980, CS-3416)",
       "the XML escaping replaces the XML special characters by entities and keeps valid UTF-8, "
       "tab, newline and carriage return unchanged",
       {"escape ASCII text with and without special characters",
        "escape tab, newline, carriage return and DEL",
        "escape UTF-8 sequences of 2, 3 and 4 bytes",
        "pass nullptr",
        "append to a string that holds text"},
       "the special characters are entities, everything else is unchanged, nullptr is rejected, the escaped text "
       "is appended",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_xml_escape_valid},
      {"XMLESC-02", "XML escaping of bytes XML does not allow (CS-3416)",
       "the XML escaping writes a byte that is not part of valid UTF-8 as character reference "
       "and control characters, U+FFFE and U+FFFF as U+FFFD, so the output is well-formed",
       {"escape the 0xFF separator of QRSH_COMMAND",
        "escape control characters",
        "escape overlong, surrogate, truncated and too large sequences and a lone continuation "
        "byte",
        "escape U+FFFE, U+FFFF and U+FFFD"},
       "each invalid byte is &#xHH;, each control character and non-character &#xFFFD;, "
       "U+FFFD stays unchanged",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, test_xml_escape_invalid},
      {"XMLESC-03", "XML entry names of list attributes (CS-3418)",
       "the XML writer names the entries of a list attribute after the attribute, not after the "
       "list, so a job has the same names no matter how it was submitted or modified",
       {"write a job whose lists have the names qrsh, qalter and qsub without -M give them",
        "write a list attribute that has no entry name of its own"},
       "the entries have the names of a job submitted with qsub, element for a list attribute "
       "without an entry name of its own",
       {}, {21, 22, 23, 24, 25}, test_xml_list_entry_names},
   });
}
