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
 * @brief Pins what the commlib XML parsers make of well-formed, truncated and damaged messages
 *
 * The parsers read what a peer sent, so a malformed message must keep failing the way it does. Each scenario
 * parses a message as the commlib writes it, every prefix of it, and every variant with one byte replaced by one
 * of `"<>/=` or removed. Every parse is written down as one line: the return code and, for a successful parse, the
 * fields the parser filled. The lines are hashed (FNV-1a, 64 bit); the hash of each message type is compared with
 * the one the parsers gave before their results became owned objects (CS-3262), so any difference in a return code
 * or a parsed field shows. `-v` prints the lines.
 *
 * Two further scenarios pin the wire format before the writers change (CS-3741): the incremental protocol of the
 * GMSH parser, and every parser run on every message type. Their expectations are literal lines. A last one runs
 * the inputs of the fingerprint scenarios through the value parsers and their `std::unique_ptr` bridges.
 */

#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/cl_xml_parsing.h"

#include "ocs_module_test.h"

/** @brief Whether the lines of every parse are printed */
static bool verbose = false;

/** @brief A string field of a parse result as it is written into a line
 * @param value the field, nullptr if the parser did not set it
 * @return `null`, or the value in double quotes
 */
static std::string
text(const char *value) {
   return value == nullptr ? std::string("null") : "\"" + std::string(value) + "\"";
}

/** @brief An optional string field of a parse result as it is written into a line
 * @param value the field
 * @return `null` if it is not set, or the value in double quotes
 */
static std::string
text(const std::optional<std::string> &value) {
   return text(value ? value->c_str() : nullptr);
}

/** @brief An endpoint of a parse result as it is written into a line
 * @param endpoint the endpoint, nullptr if the parser did not set it
 * @return `null`, or host, name and id
 */
static std::string
text(const cl_com_endpoint_t *endpoint) {
   if (endpoint == nullptr) {
      return "null";
   }
   return "{" + text(endpoint->comp_host.c_str()) + "," + text(endpoint->comp_name.c_str()) + "," +
          std::to_string(endpoint->comp_id) + "}";
}

/** @brief An optional endpoint of a parse result as it is written into a line
 * @param endpoint the endpoint
 * @return `null` if it is not set, or host, name and id
 */
static std::string
text(const std::optional<cl_com_endpoint_t> &endpoint) {
   return text(endpoint ? &*endpoint : nullptr);
}

/** @brief Parse a buffer as a CM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_cm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CM_t> message;
   const int ret = cl_xml_parse_CM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " df=" + std::to_string(message->df) +
              " ct=" + std::to_string(message->ct) + " ac=" + std::to_string(message->ac) +
              " port=" + std::to_string(message->port) + " dst=" + text(message->dst) +
              " rdata=" + text(message->rdata);
   }
   return line;
}

/** @brief Parse a buffer as a CRM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_crm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CRM_t> message;
   const int ret = cl_xml_parse_CRM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " cs=" + std::to_string(message->cs_condition) +
              " text=" + text(message->cs_text) + " formats=" + text(message->formats.c_str()) +
              " rdata=" + text(message->rdata) + " params=" + text(message->params);
   }
   return line;
}

/** @brief Parse a buffer as a MIH
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_mih(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_MIH_t> message;
   const int ret = cl_xml_parse_MIH(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " mid=" + std::to_string(message->mid) +
              " dl=" + std::to_string(message->dl) + " df=" + std::to_string(message->df) +
              " mat=" + std::to_string(message->mat) + " tag=" + std::to_string(message->tag) +
              " rid=" + std::to_string(message->rid);
   }
   return line;
}

/** @brief Parse a buffer as a CCM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_ccm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CCM_t> message;
   const int ret = cl_xml_parse_CCM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version);
   }
   return line;
}

/** @brief Parse a buffer as a CCRM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_ccrm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CCRM_t> message;
   const int ret = cl_xml_parse_CCRM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version);
   }
   return line;
}

/** @brief Parse a buffer as an AM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_am(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_AM_t> message;
   const int ret = cl_xml_parse_AM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " mid=" + std::to_string(message->mid);
   }
   return line;
}

/** @brief Parse a buffer as a SIM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_sim(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_SIM_t> message;
   const int ret = cl_xml_parse_SIM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version);
   }
   return line;
}

/** @brief Parse a buffer as a SIRM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_sirm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_SIRM_t> message;
   const int ret = cl_xml_parse_SIRM(buffer, length, message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " mid=" + std::to_string(message->mid) +
              " start=" + std::to_string(message->starttime) + " run=" + std::to_string(message->runtime) +
              " brm=" + std::to_string(message->application_messages_brm) +
              " bwm=" + std::to_string(message->application_messages_bwm) +
              " noc=" + std::to_string(message->application_connections_noc) +
              " status=" + std::to_string(message->application_status) + " info=" + text(message->info);
   }
   return line;
}

/** @brief A parser as the scenarios call it: bytes and length in, the line of the parse out */
using Parser = std::function<std::string(unsigned char *, unsigned long)>;

/** @brief Hash a line into a running FNV-1a hash
 * @param hash the hash so far
 * @param line the line, followed by a newline
 * @return the new hash
 */
static uint64_t
fnv1a(uint64_t hash, const std::string &line) {
   for (const char c : line + "\n") {
      hash ^= static_cast<unsigned char>(c);
      hash *= 1099511628211ULL;
   }
   return hash;
}

/** @brief Parse a message, every prefix of it and every variant with one byte replaced or removed
 *
 * Each parse gets a fresh copy of the bytes with one spare byte behind them, since the parsers write into the
 * buffer they read.
 *
 * @param name    the message type, for the printed lines
 * @param message the message as the commlib writes it
 * @param parse   the parser
 * @return the hash of all lines
 */
static uint64_t
fingerprint(const char *name, const std::string &message, const Parser &parse) {
   uint64_t hash = 14695981039346656037ULL;
   const auto run = [&](const std::string &bytes, const std::string &what) {
      std::vector<unsigned char> buffer(bytes.begin(), bytes.end());
      buffer.push_back('\0');
      const std::string line = what + ": " + parse(buffer.data(), bytes.size());
      if (verbose) {
         printf("   %s %s\n", name, line.c_str());
      }
      hash = fnv1a(hash, line);
   };

   for (std::size_t length = 0; length <= message.size(); ++length) {
      run(message.substr(0, length), "prefix " + std::to_string(length));
   }
   for (std::size_t pos = 0; pos < message.size(); ++pos) {
      for (const char replacement : std::string("\"<>/=")) {
         std::string damaged = message;
         damaged[pos] = replacement;
         run(damaged, "pos " + std::to_string(pos) + " '" + replacement + "'");
      }
      std::string shortened = message;
      shortened.erase(pos, 1);
      run(shortened, "pos " + std::to_string(pos) + " removed");
   }
   return hash;
}

/** @brief Format a message the way the commlib writes it
 * @param format the format string of the message
 * @param ...    its arguments
 * @return the message
 */
static std::string
format(const char *format, ...) __attribute__((format(printf, 1, 2)));

static std::string
format(const char *format, ...) {
   char buffer[1024];
   va_list args;
   va_start(args, format);
   vsnprintf(buffer, sizeof(buffer), format, args);
   va_end(args);
   return buffer;
}

/** @brief A CM as a client sends it
 * @return the message
 */
static std::string
cm_message() {
   return format(CL_CONNECT_MESSAGE, CL_CONNECT_MESSAGE_VERSION, "bin", CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE,
                 "server.example.com", "qmaster", 1UL, "client.example.com", "qsub", 4711UL, 6444UL,
                 CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED);
}

/** @brief A CRM as a service sends it
 * @return the message
 */
static std::string
crm_message() {
   return format(CL_CONNECT_RESPONSE_MESSAGE, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                 CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED, "access denied", "client.example.com",
                 "qsub", 4711UL, "gdi_timeout=60:gdi_retries=0");
}

/** @brief A MIH as the commlib sends it
 * @return the message
 */
static std::string
mih_message() {
   return format(CL_MIH_MESSAGE, CL_MIH_MESSAGE_VERSION, 42UL, 1024UL, CL_MIH_MESSAGE_DATA_FORMAT_BIN,
                 CL_MIH_MESSAGE_ACK_TYPE_SYNC, 7UL, 41UL);
}

/** @brief Compare the hash of a message type with the pinned one and print it if it differs
 * @param name     the message type
 * @param hash     the hash of its parses
 * @param expected the pinned hash
 * @return true if they are equal
 */
static bool
same(const char *name, const uint64_t hash, const uint64_t expected) {
   if (hash != expected) {
      printf("   %s: hash 0x%016llx, pinned 0x%016llx\n", name, static_cast<unsigned long long>(hash),
             static_cast<unsigned long long>(expected));
   }
   return hash == expected;
}

/**
 * @brief The parses of the connect and close messages and of the MIH stay what they were [T01-T09]
 * @return nothing; CHECK records the results
 */
static void
test_connect_messages() {
   const std::string valid_cm = cm_message();
   std::vector<unsigned char> cm(valid_cm.begin(), valid_cm.end());
   cm.push_back('\0');
   const std::string parsed = parse_cm(cm.data(), valid_cm.size());
   const std::string expected = std::to_string(CL_RETVAL_OK) + " v=\"0.4\" df=" + std::to_string(CL_CM_DF_BIN) +
                                " ct=" + std::to_string(CL_CM_CT_MESSAGE) + " ac=" + std::to_string(CL_CM_AC_ENABLED) +
                                " port=6444 dst={\"server.example.com\",\"qmaster\",1}"
                                " rdata={\"client.example.com\",\"qsub\",4711}";
   if (parsed != expected) {
      printf("   CM parsed as %s\n", parsed.c_str());
   }
   CHECK(1, "a CM as a client sends it is parsed field by field", parsed == expected);
   const std::string ccm = format(CL_CCM_MESSAGE, CL_CCM_MESSAGE_VERSION);
   const std::string ccrm = format(CL_CCRM_MESSAGE, CL_CCRM_MESSAGE_VERSION);
   CHECK(2, "CM: every prefix and damaged variant parses as before",
         same("CM", fingerprint("CM", valid_cm, parse_cm), 0xb2f7ca86452a3d36ULL));
   CHECK(3, "CRM: every prefix and damaged variant parses as before",
         same("CRM", fingerprint("CRM", crm_message(), parse_crm), 0xff1614906ced1c9eULL));
   CHECK(4, "MIH: every prefix and damaged variant parses as before",
         same("MIH", fingerprint("MIH", mih_message(), parse_mih), 0xed20c6f18974ca8fULL));
   CHECK(5, "CCM: every prefix and damaged variant parses as before",
         same("CCM", fingerprint("CCM", ccm, parse_ccm), 0x67494063ccbb79c4ULL));
   CHECK(6, "CCRM: every prefix and damaged variant parses as before",
         same("CCRM", fingerprint("CCRM", ccrm, parse_ccrm), 0x8c670f20cc7fa81eULL));
}

/**
 * @brief The parses of the acknowledgement and the status messages stay what they were [T11-T13]
 * @return nothing; CHECK records the results
 */
static void
test_status_messages() {
   const std::string am = format(CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION, 4711UL);
   const std::string sim = format(CL_SIM_MESSAGE, CL_SIM_MESSAGE_VERSION);
   const std::string sirm = format(CL_SIRM_MESSAGE, CL_SIRM_MESSAGE_VERSION, 42UL, 1700000000UL, 3600UL, 3UL, 4UL,
                                   5UL, 0UL, "qmaster &lt;running&gt;");
   CHECK(11, "AM: every prefix and damaged variant parses as before",
         same("AM", fingerprint("AM", am, parse_am), 0x5215383b1651f916ULL));
   CHECK(12, "SIM: every prefix and damaged variant parses as before",
         same("SIM", fingerprint("SIM", sim, parse_sim), 0x67494063ccbb79c4ULL));
   CHECK(13, "SIRM: every prefix and damaged variant parses as before",
         same("SIRM", fingerprint("SIRM", sirm, parse_sirm), 0x5692bb432be0fe26ULL));
}

/** @brief The GMSH the incremental scenarios feed: dl 133, 25 bytes */
static const char *const OCS_TEST_GMSH = "<gmsh><dl>133</dl></gmsh>";

/**
 * @brief Run cl_xml_parse_GMSH() and write its result as one line
 *
 * The parser reads one byte beyond the length (`<=` loop), so the buffer must hold it; the caller in
 * cl_tcp_framework.cc puts a NUL there.
 *
 * @param buffer the bytes, changed by the parser, with at least one byte behind @p length
 * @param length how many
 * @return `ret=<code> dl=<dl> used=<used length>`
 */
static std::string
ocs_test_gmsh_line(unsigned char *buffer, const unsigned long length) {
   cl_com_GMSH_t header{};
   header.dl = 4711;   // the parser resets it
   unsigned long used = 4711;
   const int ret = cl_xml_parse_GMSH(buffer, length, &header, &used);
   return "ret=" + std::to_string(ret - CL_RETVAL_OK) + " dl=" + std::to_string(header.dl) +
          " used=" + std::to_string(used);
}

/**
 * @brief The expected line of a GMSH parse that returns CL_RETVAL_OK
 * @param dl the dl expected
 * @param used the used length expected
 * @return the line
 */
static std::string
ocs_test_gmsh_expected(const unsigned long dl, const unsigned long used) {
   return "ret=0 dl=" + std::to_string(dl) + " used=" + std::to_string(used);
}

/**
 * @brief Parse a fresh copy of a text as GMSH, with a NUL behind it as the caller provides
 * @param text the text
 * @return the line of the parse
 */
static std::string
ocs_test_gmsh_parse(const std::string &text) {
   std::vector<unsigned char> buffer(text.begin(), text.end());
   buffer.push_back('\0');
   return ocs_test_gmsh_line(buffer.data(), text.size());
}

/**
 * @brief Compare a parse line with the expected one and print both if they differ
 * @param what the case
 * @param line the line of the parse
 * @param expected the expected line
 * @return true if they are equal
 */
static bool
ocs_test_same_line(const std::string &what, const std::string &line, const std::string &expected) {
   if (verbose || line != expected) {
      printf("   %s%s: %s%s%s\n", line == expected ? "" : "DIFF ", what.c_str(), line.c_str(),
             line == expected ? "" : ", expected ", line == expected ? "" : expected.c_str());
   }
   return line == expected;
}

/**
 * @brief The incremental protocol of cl_xml_parse_GMSH(): prefixes, damaged bytes, feeding, values [T21-T25]
 *
 * The parser always returns CL_RETVAL_OK; `used == 0` means the closing `</gmsh>` was not seen. The expectations
 * are worked out from the parser as it is. A damaged closing tag can leave dl set with used 0, a damaged `<` of
 * `</dl>` resets the start of dl. Parsing the same buffer again as it grows loses dl, because the parser writes a
 * NUL over every `>` it passes - the caller parses once, when the header is complete.
 *
 * @return nothing; CHECK records the results
 */
static void
test_gmsh_incremental() {
   const std::string gmsh = OCS_TEST_GMSH;

   bool prefix_ok = true;
   for (std::size_t length = 0; length <= gmsh.size(); ++length) {
      // dl needs the '>' of "</dl>" (index 17), used the '>' of "</gmsh>" (index 24)
      const unsigned long dl = length >= 18 ? 133 : 0;
      const unsigned long used = length == 25 ? 25 : 0;
      prefix_ok = ocs_test_same_line("GMSH prefix " + std::to_string(length),
                                     ocs_test_gmsh_parse(gmsh.substr(0, length)), ocs_test_gmsh_expected(dl, used)) &&
                  prefix_ok;
   }
   CHECK(21, "GMSH: every prefix gives dl once </dl> is complete and used only for the whole header", prefix_ok);

   // replaced by 'X', per position: {dl, used}
   const std::pair<unsigned long, unsigned long> replaced[] = {
      {133, 25}, {133, 25}, {133, 25}, {133, 25}, {133, 25}, {133, 25},   // <gmsh>: not needed
      {0, 25}, {0, 25}, {0, 25}, {0, 25},                                  // <dl>: no start of dl
      {0, 25}, {1, 25}, {13, 25},                                          // the digits: read up to the first non-digit
      {0, 25}, {0, 25}, {0, 25}, {0, 25}, {0, 25},                         // </dl>: no end of dl
      {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0} // </gmsh>: not closed
   };
   bool replaced_ok = true;
   for (std::size_t pos = 0; pos < gmsh.size(); ++pos) {
      std::string damaged = gmsh;
      damaged[pos] = 'X';
      replaced_ok = ocs_test_same_line("GMSH pos " + std::to_string(pos) + " 'X'", ocs_test_gmsh_parse(damaged),
                                       ocs_test_gmsh_expected(replaced[pos].first, replaced[pos].second)) &&
                    replaced_ok;
   }
   CHECK(22, "GMSH: every one-byte replacement gives the pinned dl and used length", replaced_ok);

   // removed, per position: {dl, used}; the whole header is 24 bytes then
   const std::pair<unsigned long, unsigned long> removed[] = {
      {133, 24}, {133, 24}, {133, 24}, {133, 24}, {133, 24}, {133, 24},   // <gmsh>: not needed
      {0, 24}, {0, 24}, {0, 24}, {0, 24},                                  // <dl>: no start of dl
      {33, 24}, {13, 24}, {13, 24},                                        // the digits
      {0, 24}, {0, 24}, {0, 24}, {0, 24}, {0, 24},                         // </dl>: no end of dl
      {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0}, {133, 0} // </gmsh>: not closed
   };
   bool removed_ok = true;
   for (std::size_t pos = 0; pos < gmsh.size(); ++pos) {
      std::string shortened = gmsh;
      shortened.erase(pos, 1);
      removed_ok = ocs_test_same_line("GMSH pos " + std::to_string(pos) + " removed", ocs_test_gmsh_parse(shortened),
                                      ocs_test_gmsh_expected(removed[pos].first, removed[pos].second)) && removed_ok;
   }
   CHECK(23, "GMSH: every one-byte removal gives the pinned dl and used length", removed_ok);

   // byte by byte into one buffer, parsed in place after every byte
   bool fed_ok = true;
   std::vector<unsigned char> buffer(gmsh.size() + 1, '\0');
   for (std::size_t length = 1; length <= gmsh.size(); ++length) {
      buffer[length - 1] = static_cast<unsigned char>(gmsh[length - 1]);
      fed_ok = ocs_test_same_line("GMSH fed " + std::to_string(length), ocs_test_gmsh_line(buffer.data(), length),
                                  ocs_test_gmsh_expected(0, length == 25 ? 25 : 0)) && fed_ok;
   }
   CHECK(24, "GMSH: parsed again while it grows, the header is closed but dl is lost", fed_ok);

   const std::pair<const char *, std::string> values[] = {
      {"<gmsh><dl>0</dl></gmsh>", ocs_test_gmsh_expected(0, 23)},
      {"<gmsh><dl>18446744073709551615</dl></gmsh>", ocs_test_gmsh_expected(ULONG_MAX, 42)},
      {"<gmsh><dl>18446744073709551616</dl></gmsh>", ocs_test_gmsh_expected(0, 42)},   // out of range
      // a sign is no digit: "-1", the form %ld wrote ULONG_MAX in before CS-3742, is read as 0
      {"<gmsh><dl>-1</dl></gmsh>", ocs_test_gmsh_expected(0, 24)},
      {"<gmsh><dl> 7</dl></gmsh>", ocs_test_gmsh_expected(7, 24)},                     // leading space skipped
   };
   bool values_ok = true;
   for (const auto &[text, expected] : values) {
      values_ok = ocs_test_same_line(std::string("GMSH ") + text, ocs_test_gmsh_parse(text), expected) && values_ok;
   }
   cl_com_GMSH_t header{};
   unsigned long used = 0;
   std::string text = gmsh;
   values_ok = cl_xml_parse_GMSH(reinterpret_cast<unsigned char *>(text.data()), text.size(), nullptr, &used) ==
               CL_RETVAL_PARAMS &&
               cl_xml_parse_GMSH(nullptr, text.size(), &header, &used) == CL_RETVAL_PARAMS && values_ok;
   CHECK(25, "GMSH: 0, ULONG_MAX, out of range, -1 and a leading space give the pinned dl; no header is refused",
         values_ok);
}

/** @brief One valid message of every type, for the cross-type matrix */
static const std::pair<const char *, const char *> ocs_test_matrix_messages[] = {
   {"GMSH", "<gmsh><dl>133</dl></gmsh>"},
   {"MIH", "<mih version=\"0.1\"><mid>42</mid><dl>1024</dl><df>bin</df><mat>sync</mat><tag>7</tag><rid>41</rid>"
           "</mih>"},
   {"CM", "<cm version=\"0.4\"><df>bin</df><ct>message</ct><dst host=\"server.example.com\" comp=\"qmaster\" id=\"1\">"
          "</dst><rdata host=\"client.example.com\" comp=\"qsub\" id=\"4711\"></rdata><port>6444</port>"
          "<ac>enabled</ac></cm>"},
   {"CRM", "<crm version=\"0.3\"><cs condition=\"connected\">ok</cs><rdata host=\"server.example.com\" "
           "comp=\"qmaster\" id=\"1\"></rdata><params>gdi_timeout=60</params></crm>"},
   {"AM", "<am version=\"0.1\"><mid>4711</mid></am>"},
   {"SIM", "<sim version=\"0.1\"></sim>"},
   {"SIRM", "<sirm version=\"0.1\"><mid>42</mid><starttime>1700000000</starttime><runtime>3600</runtime>"
            "<application><messages><brm>3</brm><bwm>4</bwm></messages><connections><noc>5</noc></connections>"
            "<status>1</status></application><info>qmaster running</info></sirm>"},
   {"CCM", "<ccm version=\"0.1\"></ccm>"},
   {"CCRM", "<ccrm version=\"0.1\"></ccrm>"},
};

/**
 * @brief The name of a parser's return code in a matrix line
 * @param ret the return code
 * @return `ok`, `unknown`, or the number
 */
static std::string
ocs_test_ret_name(const int ret) {
   if (ret == CL_RETVAL_OK) {
      return "ok";
   }
   if (ret == CL_RETVAL_UNKNOWN) {
      return "unknown";
   }
   return std::to_string(ret);
}

/**
 * @brief Append a field name to the list of filled fields
 * @param filled the list so far
 * @param name the field
 * @param set whether it was filled
 * @return nothing
 */
static void
ocs_test_filled(std::string &filled, const char *name, const bool set) {
   if (set) {
      filled += filled.empty() ? name : std::string(",") + name;
   }
}

/**
 * @brief The matrix line of a parse: return code and the fields that were filled, also by a failed parse
 * @param ret the return code
 * @param filled the filled fields
 * @return `<ret> filled=<fields>` or `<ret> filled=-`
 */
static std::string
ocs_test_matrix_line(const int ret, const std::string &filled) {
   return ocs_test_ret_name(ret) + " filled=" + (filled.empty() ? "-" : filled);
}

/**
 * @brief cl_xml_parse_CM() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_cm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CM_t> m;
   const int ret = cl_xml_parse_CM(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
      ocs_test_filled(filled, "df", m->df != CL_CM_DF_UNDEFINED);
      ocs_test_filled(filled, "ct", m->ct != CL_CM_CT_UNDEFINED);
      ocs_test_filled(filled, "ac", m->ac != CL_CM_AC_UNDEFINED);
      ocs_test_filled(filled, "port", m->port != 0);
      ocs_test_filled(filled, "dst", m->dst.has_value());
      ocs_test_filled(filled, "rdata", m->rdata.has_value());
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief cl_xml_parse_CRM() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_crm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_CRM_t> m;
   const int ret = cl_xml_parse_CRM(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
      ocs_test_filled(filled, "cs", m->cs_condition != CL_CRM_CS_UNDEFINED);
      ocs_test_filled(filled, "text", m->cs_text.has_value());
      ocs_test_filled(filled, "rdata", m->rdata.has_value());
      ocs_test_filled(filled, "params", m->params.has_value());
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief cl_xml_parse_MIH() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_mih(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_MIH_t> m;
   const int ret = cl_xml_parse_MIH(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
      ocs_test_filled(filled, "mid", m->mid != 0);
      ocs_test_filled(filled, "dl", m->dl != 0);
      ocs_test_filled(filled, "df", m->df != CL_MIH_DF_UNDEFINED);
      ocs_test_filled(filled, "mat", m->mat != CL_MIH_MAT_UNDEFINED);
      ocs_test_filled(filled, "tag", m->tag != 0);
      ocs_test_filled(filled, "rid", m->rid != 0);
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief cl_xml_parse_AM() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_am(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_AM_t> m;
   const int ret = cl_xml_parse_AM(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
      ocs_test_filled(filled, "mid", m->mid != 0);
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief A parser of a message that carries nothing but its version, as a matrix line
 * @tparam T the parsed message type
 * @param parse the parser
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
template<typename T>
static std::string
ocs_test_matrix_version(int (*parse)(unsigned char *, unsigned long, std::unique_ptr<T> &), unsigned char *buffer,
                        const unsigned long length) {
   std::unique_ptr<T> m;
   const int ret = parse(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief cl_xml_parse_SIRM() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_sirm(unsigned char *buffer, const unsigned long length) {
   std::unique_ptr<cl_com_SIRM_t> m;
   const int ret = cl_xml_parse_SIRM(buffer, length, m);
   std::string filled;
   if (m != nullptr) {
      ocs_test_filled(filled, "v", m->version.has_value());
      ocs_test_filled(filled, "mid", m->mid != 0);
      ocs_test_filled(filled, "start", m->starttime != 0);
      ocs_test_filled(filled, "run", m->runtime != 0);
      ocs_test_filled(filled, "brm", m->application_messages_brm != 0);
      ocs_test_filled(filled, "bwm", m->application_messages_bwm != 0);
      ocs_test_filled(filled, "noc", m->application_connections_noc != 0);
      ocs_test_filled(filled, "status", m->application_status != 0);
      ocs_test_filled(filled, "info", m->info.has_value());
   }
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief Run one parser over every message of the matrix and compare each line with the pinned one
 * @param parser_name the parser, for the lines
 * @param parse the parser
 * @param expected the pinned line per message, in the order of #ocs_test_matrix_messages
 * @return true if every line is the pinned one
 */
static bool
ocs_test_matrix_row(const char *parser_name, const Parser &parse, const std::vector<std::string> &expected) {
   bool ok = true;
   std::size_t i = 0;
   for (const auto &[message_name, message] : ocs_test_matrix_messages) {
      std::vector<unsigned char> buffer(message, message + strlen(message));
      buffer.push_back('\0');
      const std::string line = parse(buffer.data(), strlen(message));
      ok = ocs_test_same_line(std::string(parser_name) + " on " + message_name, line, expected.at(i)) && ok;
      ++i;
   }
   return ok;
}

/**
 * @brief Every parser on every message type: return code and filled fields as pinned [T31-T38]
 *
 * The parsers look for their tags wherever they are, so most of them accept any message and fill what shares a
 * tag name (mid, dl, df, rdata) plus the version. Only the CM parser refuses: it requires `<port>`. A failed parse
 * leaves what it filled before the check.
 *
 * @return nothing; CHECK records the results
 */
static void
test_cross_type_matrix() {
   //                 GMSH   MIH    CM     CRM    AM     SIM    SIRM   CCM    CCRM
   CHECK(31, "matrix: cl_xml_parse_CM() refuses every other type, keeping a df it found",
         ocs_test_matrix_row("CM", ocs_test_matrix_cm,
                             {"unknown filled=-", "unknown filled=df", "ok filled=v,df,ct,ac,port,dst,rdata",
                              "unknown filled=-", "unknown filled=-", "unknown filled=-", "unknown filled=-",
                              "unknown filled=-", "unknown filled=-"}));
   CHECK(32, "matrix: cl_xml_parse_CRM() accepts every type, reading the version and the rdata of a CM",
         ocs_test_matrix_row("CRM", ocs_test_matrix_crm,
                             {"ok filled=-", "ok filled=v", "ok filled=v,rdata", "ok filled=v,cs,text,rdata,params",
                              "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v"}));
   CHECK(33, "matrix: cl_xml_parse_MIH() accepts every type, reading dl, df and mid where they appear",
         ocs_test_matrix_row("MIH", ocs_test_matrix_mih,
                             {"ok filled=dl", "ok filled=v,mid,dl,df,mat,tag,rid", "ok filled=v,df", "ok filled=v",
                              "ok filled=v,mid", "ok filled=v", "ok filled=v,mid", "ok filled=v", "ok filled=v"}));
   CHECK(34, "matrix: cl_xml_parse_AM() accepts every type, reading mid where it appears",
         ocs_test_matrix_row("AM", ocs_test_matrix_am,
                             {"ok filled=-", "ok filled=v,mid", "ok filled=v", "ok filled=v", "ok filled=v,mid",
                              "ok filled=v", "ok filled=v,mid", "ok filled=v", "ok filled=v"}));
   const std::vector<std::string> version_only = {"ok filled=-", "ok filled=v", "ok filled=v", "ok filled=v",
                                                  "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v",
                                                  "ok filled=v"};
   CHECK(35, "matrix: cl_xml_parse_SIM() accepts every type, reading the version",
         ocs_test_matrix_row("SIM", [](unsigned char *b, const unsigned long l) {
            return ocs_test_matrix_version<cl_com_SIM_t>(cl_xml_parse_SIM, b, l);
         }, version_only));
   CHECK(36, "matrix: cl_xml_parse_SIRM() accepts every type, reading mid where it appears",
         ocs_test_matrix_row("SIRM", ocs_test_matrix_sirm,
                             {"ok filled=-", "ok filled=v,mid", "ok filled=v", "ok filled=v", "ok filled=v,mid",
                              "ok filled=v", "ok filled=v,mid,start,run,brm,bwm,noc,status,info", "ok filled=v",
                              "ok filled=v"}));
   CHECK(37, "matrix: cl_xml_parse_CCM() accepts every type, reading the version",
         ocs_test_matrix_row("CCM", [](unsigned char *b, const unsigned long l) {
            return ocs_test_matrix_version<cl_com_CCM_t>(cl_xml_parse_CCM, b, l);
         }, version_only));
   CHECK(38, "matrix: cl_xml_parse_CCRM() accepts every type, reading the version",
         ocs_test_matrix_row("CCRM", [](unsigned char *b, const unsigned long l) {
            return ocs_test_matrix_version<cl_com_CCRM_t>(cl_xml_parse_CCRM, b, l);
         }, version_only));
}

/**
 * @brief An endpoint with every field, for comparing two parse results
 * @param endpoint the endpoint
 * @return `null` if it is not set, else host, name, id, address and key
 */
static std::string
ocs_test_dump(const std::optional<cl_com_endpoint_t> &endpoint) {
   if (!endpoint) {
      return "null";
   }
   return "{" + text(endpoint->comp_host.c_str()) + "," + text(endpoint->comp_name.c_str()) + "," +
          std::to_string(endpoint->comp_id) + "," + std::to_string(endpoint->addr.s_addr) + "," +
          text(endpoint->hash_id.c_str()) + "}";
}

/**
 * @brief Every field of a parsed CM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_CM_t &m) {
   return "v=" + text(m.version) + " df=" + std::to_string(m.df) + " ct=" + std::to_string(m.ct) +
          " ac=" + std::to_string(m.ac) + " port=" + std::to_string(m.port) + " dst=" + ocs_test_dump(m.dst) +
          " rdata=" + ocs_test_dump(m.rdata);
}

/**
 * @brief Every field of a parsed CRM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_CRM_t &m) {
   return "v=" + text(m.version) + " cs=" + std::to_string(m.cs_condition) + " text=" + text(m.cs_text) +
          " formats=" + text(m.formats.c_str()) + " rdata=" + ocs_test_dump(m.rdata) + " params=" + text(m.params);
}

/**
 * @brief Every field of a parsed MIH, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_MIH_t &m) {
   return "v=" + text(m.version) + " mid=" + std::to_string(m.mid) + " dl=" + std::to_string(m.dl) +
          " df=" + std::to_string(m.df) + " mat=" + std::to_string(m.mat) + " tag=" + std::to_string(m.tag) +
          " rid=" + std::to_string(m.rid);
}

/**
 * @brief Every field of a parsed AM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_AM_t &m) {
   return "v=" + text(m.version) + " mid=" + std::to_string(m.mid);
}

/**
 * @brief Every field of a parsed SIM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_SIM_t &m) {
   return "v=" + text(m.version);
}

/**
 * @brief Every field of a parsed SIRM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_SIRM_t &m) {
   return "v=" + text(m.version) + " mid=" + std::to_string(m.mid) + " start=" + std::to_string(m.starttime) +
          " run=" + std::to_string(m.runtime) + " brm=" + std::to_string(m.application_messages_brm) +
          " bwm=" + std::to_string(m.application_messages_bwm) +
          " noc=" + std::to_string(m.application_connections_noc) +
          " status=" + std::to_string(m.application_status) + " info=" + text(m.info);
}

/**
 * @brief Every field of a parsed CCM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_CCM_t &m) {
   return "v=" + text(m.version);
}

/**
 * @brief Every field of a parsed CCRM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const cl_com_CCRM_t &m) {
   return "v=" + text(m.version);
}

/**
 * @brief An endpoint with every field set, for a message that is parsed into again
 * @return the endpoint
 */
static cl_com_endpoint_t
ocs_test_stale_endpoint() {
   cl_com_endpoint_t endpoint;
   endpoint.comp_host = "stale.example.com";
   endpoint.comp_name = "stale";
   endpoint.comp_id = 99;
   endpoint.addr.s_addr = 0x01020304;
   endpoint.hash_id = "stale-key";
   return endpoint;
}

/**
 * @brief A CM with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static cl_com_CM_t
ocs_test_stale_cm() {
   cl_com_CM_t m;
   m.version = "stale";
   m.df = CL_CM_DF_XML;
   m.ct = CL_CM_CT_STREAM;
   m.ac = CL_CM_AC_DISABLED;
   m.port = 1;
   m.dst = ocs_test_stale_endpoint();
   m.rdata = ocs_test_stale_endpoint();
   return m;
}

/**
 * @brief A CRM with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static cl_com_CRM_t
ocs_test_stale_crm() {
   cl_com_CRM_t m;
   m.version = "stale";
   m.cs_condition = CL_CRM_CS_NOT_READY;
   m.cs_text = "stale text";
   m.formats = "stale formats";
   m.rdata = ocs_test_stale_endpoint();
   m.params = "stale=1";
   return m;
}

/**
 * @brief A MIH with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static cl_com_MIH_t
ocs_test_stale_mih() {
   cl_com_MIH_t m;
   m.version = "stale";
   m.mid = 1;
   m.dl = 2;
   m.df = CL_MIH_DF_SIRM;
   m.mat = CL_MIH_MAT_NAK;
   m.tag = 3;
   m.rid = 4;
   return m;
}

/**
 * @brief An AM with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static cl_com_AM_t
ocs_test_stale_am() {
   cl_com_AM_t m;
   m.version = "stale";
   m.mid = 1;
   return m;
}

/**
 * @brief A SIRM with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static cl_com_SIRM_t
ocs_test_stale_sirm() {
   cl_com_SIRM_t m;
   m.version = "stale";
   m.mid = 1;
   m.starttime = 2;
   m.runtime = 3;
   m.application_messages_brm = 4;
   m.application_messages_bwm = 5;
   m.application_connections_noc = 6;
   m.application_status = 7;
   m.info = "stale info";
   return m;
}

/**
 * @brief A message that carries nothing but its version, with the version set, as left from an earlier parse
 * @tparam T the message type
 * @return the message
 */
template<typename T>
static T
ocs_test_stale_version_only() {
   T m;
   m.version = "stale";
   return m;
}

/**
 * @brief The inputs of the fingerprint scenarios: a message, every prefix of it and every variant with one byte
 *        replaced by one of `"<>/=` or removed
 * @param message the message as the commlib writes it
 * @return the inputs with their names, in the order fingerprint() parses them
 */
static std::vector<std::pair<std::string, std::string>>
ocs_test_variants(const std::string &message) {
   std::vector<std::pair<std::string, std::string>> variants;
   for (std::size_t length = 0; length <= message.size(); ++length) {
      variants.emplace_back("prefix " + std::to_string(length), message.substr(0, length));
   }
   for (std::size_t pos = 0; pos < message.size(); ++pos) {
      for (const char replacement : std::string("\"<>/=")) {
         std::string damaged = message;
         damaged[pos] = replacement;
         variants.emplace_back("pos " + std::to_string(pos) + " '" + replacement + "'", damaged);
      }
      std::string shortened = message;
      shortened.erase(pos, 1);
      variants.emplace_back("pos " + std::to_string(pos) + " removed", shortened);
   }
   return variants;
}

/**
 * @brief The result of one parse for comparing: return code, every field, and the buffer afterwards
 * @param ret the return code
 * @param fields the fields as ocs_test_dump() writes them, or `null` for no message
 * @param buffer the buffer after the parse
 * @return one line
 */
static std::string
ocs_test_parse_result(const int ret, const std::string &fields, const std::vector<unsigned char> &buffer) {
   std::string bytes;
   for (const unsigned char c : buffer) {
      char hex[3];
      snprintf(hex, sizeof(hex), "%02x", c);
      bytes += hex;
   }
   return std::to_string(ret) + " " + fields + " buffer=" + bytes;
}

/**
 * @brief Parse every input of a fingerprint scenario with the bridge and with the value parser and compare
 *
 * Each input is parsed from three fresh copies: by the bridge into a new `std::unique_ptr`, by the value parser
 * into a default value, and by the value parser into @p stale. Bridge and fresh value must give the same return
 * code, fields and buffer bytes; so must the stale value and the fresh one, which shows that no field of an earlier
 * parse survives.
 *
 * @tparam T the parsed message type
 * @param name the message type, for the printed lines
 * @param message the message as the commlib writes it
 * @param bridge the parser that allocates the message
 * @param value the parser that fills a value of the caller
 * @param stale a value with every field set, parsed into again
 * @param[out] reuse_ok set to false if a parse into @p stale differs from one into a fresh value
 * @return true if bridge and value parser agree on every input
 */
template<typename T>
static bool
ocs_test_bridge_equivalence(const char *name, const std::string &message,
                            int (*bridge)(unsigned char *, unsigned long, std::unique_ptr<T> &),
                            int (*value)(unsigned char *, unsigned long, T &), const T &stale, bool &reuse_ok) {
   bool ok = true;
   for (const auto &[what, bytes] : ocs_test_variants(message)) {
      std::vector<unsigned char> bridge_buffer(bytes.begin(), bytes.end());
      bridge_buffer.push_back('\0');
      std::vector<unsigned char> value_buffer = bridge_buffer;
      std::vector<unsigned char> stale_buffer = bridge_buffer;

      std::unique_ptr<T> owned;
      const int bridge_ret = bridge(bridge_buffer.data(), bytes.size(), owned);
      const std::string by_bridge = ocs_test_parse_result(bridge_ret, owned ? ocs_test_dump(*owned) : "null",
                                                          bridge_buffer);
      T fresh;
      const int value_ret = value(value_buffer.data(), bytes.size(), fresh);
      const std::string by_value = ocs_test_parse_result(value_ret, ocs_test_dump(fresh), value_buffer);
      T reused = stale;
      const int stale_ret = value(stale_buffer.data(), bytes.size(), reused);
      const std::string by_stale = ocs_test_parse_result(stale_ret, ocs_test_dump(reused), stale_buffer);

      if (verbose || by_bridge != by_value) {
         printf("   %s%s %s: bridge %s, value %s\n", by_bridge == by_value ? "" : "DIFF ", name, what.c_str(),
                by_bridge.c_str(), by_value.c_str());
      }
      if (by_stale != by_value) {
         printf("   DIFF %s %s: reused value %s, fresh value %s\n", name, what.c_str(), by_stale.c_str(),
                by_value.c_str());
         reuse_ok = false;
      }
      ok = by_bridge == by_value && ok;
   }
   return ok;
}

/**
 * @brief The parameter checks of a bridge and its value parser
 *
 * No buffer is refused by both, the bridge leaving its message null; a set message is refused by the bridge and
 * left as it is. The value parser resets its value also when it refuses.
 *
 * @tparam T the parsed message type
 * @param bridge the parser that allocates the message
 * @param value the parser that fills a value of the caller
 * @param stale a value with every field set
 * @return true if all checks hold
 */
template<typename T>
static bool
ocs_test_bridge_params(int (*bridge)(unsigned char *, unsigned long, std::unique_ptr<T> &),
                       int (*value)(unsigned char *, unsigned long, T &), const T &stale) {
   unsigned char buffer[] = "<x></x>";
   std::unique_ptr<T> none;
   const bool no_buffer = bridge(nullptr, sizeof(buffer) - 1, none) == CL_RETVAL_PARAMS && none == nullptr;
   auto set = std::make_unique<T>(stale);
   const T *const before = set.get();
   const bool already_set = bridge(buffer, sizeof(buffer) - 1, set) == CL_RETVAL_PARAMS && set.get() == before &&
                            ocs_test_dump(*set) == ocs_test_dump(stale) &&
                            std::string(reinterpret_cast<char *>(buffer)) == "<x></x>";
   T reused = stale;
   const bool value_no_buffer = value(nullptr, sizeof(buffer) - 1, reused) == CL_RETVAL_PARAMS &&
                                ocs_test_dump(reused) == ocs_test_dump(T{});
   return no_buffer && already_set && value_no_buffer;
}

/**
 * @brief The bridges give what the value parsers give, and a reused value keeps nothing of before [T41-T50]
 *
 * Runs every input of the fingerprint scenarios T02-T06 and T11-T13 through cl_xml_parse_X() and
 * ocs_xml_parse_x() (CS-3741).
 *
 * @return nothing; CHECK records the results
 */
static void
test_value_parsers() {
   const std::string am = format(CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION, 4711UL);
   const std::string sim = format(CL_SIM_MESSAGE, CL_SIM_MESSAGE_VERSION);
   const std::string sirm = format(CL_SIRM_MESSAGE, CL_SIRM_MESSAGE_VERSION, 42UL, 1700000000UL, 3600UL, 3UL, 4UL,
                                   5UL, 0UL, "qmaster &lt;running&gt;");
   const std::string ccm = format(CL_CCM_MESSAGE, CL_CCM_MESSAGE_VERSION);
   const std::string ccrm = format(CL_CCRM_MESSAGE, CL_CCRM_MESSAGE_VERSION);
   bool reuse_ok = true;

   CHECK(41, "CM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_CM_t>("CM", cm_message(), cl_xml_parse_CM, ocs_xml_parse_cm,
                                                  ocs_test_stale_cm(), reuse_ok));
   CHECK(42, "CRM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_CRM_t>("CRM", crm_message(), cl_xml_parse_CRM, ocs_xml_parse_crm,
                                                   ocs_test_stale_crm(), reuse_ok));
   CHECK(43, "MIH: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_MIH_t>("MIH", mih_message(), cl_xml_parse_MIH, ocs_xml_parse_mih,
                                                   ocs_test_stale_mih(), reuse_ok));
   CHECK(44, "CCM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_CCM_t>("CCM", ccm, cl_xml_parse_CCM, ocs_xml_parse_ccm,
                                                   ocs_test_stale_version_only<cl_com_CCM_t>(), reuse_ok));
   CHECK(45, "CCRM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_CCRM_t>("CCRM", ccrm, cl_xml_parse_CCRM, ocs_xml_parse_ccrm,
                                                    ocs_test_stale_version_only<cl_com_CCRM_t>(), reuse_ok));
   CHECK(46, "AM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_AM_t>("AM", am, cl_xml_parse_AM, ocs_xml_parse_am, ocs_test_stale_am(),
                                                  reuse_ok));
   CHECK(47, "SIM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_SIM_t>("SIM", sim, cl_xml_parse_SIM, ocs_xml_parse_sim,
                                                   ocs_test_stale_version_only<cl_com_SIM_t>(), reuse_ok));
   CHECK(48, "SIRM: bridge and value parser give the same code, fields and buffer on every input",
         ocs_test_bridge_equivalence<cl_com_SIRM_t>("SIRM", sirm, cl_xml_parse_SIRM, ocs_xml_parse_sirm,
                                                    ocs_test_stale_sirm(), reuse_ok));
   CHECK(49, "a value filled by an earlier parse gives the same result as a fresh one on every input", reuse_ok);

   const bool params_ok =
           ocs_test_bridge_params<cl_com_CM_t>(cl_xml_parse_CM, ocs_xml_parse_cm, ocs_test_stale_cm()) &&
           ocs_test_bridge_params<cl_com_CRM_t>(cl_xml_parse_CRM, ocs_xml_parse_crm, ocs_test_stale_crm()) &&
           ocs_test_bridge_params<cl_com_MIH_t>(cl_xml_parse_MIH, ocs_xml_parse_mih, ocs_test_stale_mih()) &&
           ocs_test_bridge_params<cl_com_CCM_t>(cl_xml_parse_CCM, ocs_xml_parse_ccm,
                                                ocs_test_stale_version_only<cl_com_CCM_t>()) &&
           ocs_test_bridge_params<cl_com_CCRM_t>(cl_xml_parse_CCRM, ocs_xml_parse_ccrm,
                                                 ocs_test_stale_version_only<cl_com_CCRM_t>()) &&
           ocs_test_bridge_params<cl_com_AM_t>(cl_xml_parse_AM, ocs_xml_parse_am, ocs_test_stale_am()) &&
           ocs_test_bridge_params<cl_com_SIM_t>(cl_xml_parse_SIM, ocs_xml_parse_sim,
                                                ocs_test_stale_version_only<cl_com_SIM_t>()) &&
           ocs_test_bridge_params<cl_com_SIRM_t>(cl_xml_parse_SIRM, ocs_xml_parse_sirm, ocs_test_stale_sirm());
   CHECK(50, "no buffer or a set message is refused by the bridges as before; a value parser resets its value",
         params_ok);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   for (int i = 1; i < argc; ++i) {
      if (strcmp(argv[i], "-v") == 0) {
         verbose = true;
      }
   }
   cl_com_setup_commlib(CL_NO_THREAD);

   int ret = ocs::module_test::run(argc, argv, {
      {"XMLMSG-01", "parses of connect, close and header messages (CS-3262)",
       "cl_xml_parse_CM(), _CRM(), _MIH(), _CCM() and _CCRM() return the same codes and fields for well-formed, "
       "truncated and damaged messages as before their results became owned objects",
       {"parse a CM as a client sends it", "parse each message, every prefix of it and every variant with one "
        "byte replaced by one of \"<>/= or removed"},
       "the CM fields are the ones sent; the hash over all parses of each type equals the pinned one",
       {}, {1, 2, 3, 4, 5, 6}, test_connect_messages},
      {"XMLMSG-02", "parses of acknowledgement and status messages (CS-3262)",
       "cl_xml_parse_AM(), _SIM() and _SIRM() return the same codes and fields for well-formed, truncated and "
       "damaged messages as before their results became owned objects",
       {"parse each message, every prefix of it and every variant with one byte replaced by one of \"<>/= or "
        "removed"},
       "the hash over all parses of each type equals the pinned one",
       {}, {11, 12, 13}, test_status_messages},
      {"XMLMSG-03", "incremental protocol of the GMSH parser (CS-3741)",
       "cl_xml_parse_GMSH() always returns CL_RETVAL_OK and reports with dl and the used length how much of the "
       "header it has seen; it reads one byte beyond the length",
       {"parse every prefix of a GMSH, every variant with one byte replaced by X or removed, each from a fresh copy "
        "with a NUL behind it", "feed the GMSH byte by byte into one buffer and parse it in place after every byte",
        "parse the dl values 0, ULONG_MAX, ULONG_MAX + 1, -1 and \" 7\"; parse without header or buffer"},
       "return code, dl and used length are the pinned ones",
       {}, {21, 22, 23, 24, 25}, test_gmsh_incremental},
      {"XMLMSG-04", "every parser on every message type (CS-3741)",
       "each cl_xml_parse_* but the GMSH parser, run on a valid message of each of the nine types, returns the "
       "pinned code and fills the pinned fields",
       {"parse a fresh copy of each valid message with each parser"},
       "one line per parser and message type with return code and filled fields equals the pinned one",
       {}, {31, 32, 33, 34, 35, 36, 37, 38}, test_cross_type_matrix},
      {"XMLMSG-05", "value parsers against the bridges (CS-3741)",
       "each ocs_xml_parse_* gives the same return code, fields and buffer bytes as the cl_xml_parse_* bridge on "
       "it, also into a value filled by an earlier parse; the bridges keep their parameter checks",
       {"parse every input of the fingerprint scenarios with the bridge, into a fresh value and into a value with "
        "every field set, each from a fresh copy", "call bridges and value parsers without buffer, and the bridges "
        "with a message already set"},
       "the three results of every input are equal; refused calls leave the message as before",
       {}, {41, 42, 43, 44, 45, 46, 47, 48, 49, 50}, test_value_parsers},
   });

   cl_com_cleanup_commlib();
   return ret;
}
