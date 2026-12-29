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
 * the inputs of the fingerprint scenarios through the value parsers into a fresh and into a reused value.
 */

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/ocs_AckMessage.h"
#include "comm/ocs_CloseMessage.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_StatusMessage.h"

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
   ocs::comm::ConnectMessage message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version) + " df=" + std::to_string(message.df) +
              " ct=" + std::to_string(message.ct) + " ac=" + std::to_string(message.ac) +
              " port=" + std::to_string(message.port) + " dst=" + text(message.dst) +
              " rdata=" + text(message.rdata);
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
   ocs::comm::ConnectResponse message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version) + " cs=" + std::to_string(message.cs_condition) +
              " text=" + text(message.cs_text) + " formats=" + text(message.formats.c_str()) +
              " rdata=" + text(message.rdata) + " params=" + text(message.params);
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
   ocs::comm::MessageInfoHeader message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version) + " mid=" + std::to_string(message.mid) +
              " dl=" + std::to_string(message.dl) + " df=" + std::to_string(message.df) +
              " mat=" + std::to_string(message.mat) + " tag=" + std::to_string(message.tag) +
              " rid=" + std::to_string(message.rid);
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
   ocs::comm::CloseRequest message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version);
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
   ocs::comm::CloseResponse message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version);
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
   ocs::comm::AckMessage message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version) + " mid=" + std::to_string(message.mid);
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
   ocs::comm::StatusInfoRequest message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version);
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
   ocs::comm::StatusInfo message;
   const int ret = message.parse(buffer, length);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message.version) + " mid=" + std::to_string(message.mid) +
              " start=" + std::to_string(message.starttime) + " run=" + std::to_string(message.runtime) +
              " brm=" + std::to_string(message.application_messages_brm) +
              " bwm=" + std::to_string(message.application_messages_bwm) +
              " noc=" + std::to_string(message.application_connections_noc) +
              " status=" + std::to_string(message.application_status) + " info=" + text(message.info);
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

/** @brief A CM as a client sends it
 * @return the message
 */
static std::string
cm_message() {
   return "<cm version=\"0.4\"><df>bin</df><ct>message</ct>"
          "<dst host=\"server.example.com\" comp=\"qmaster\" id=\"1\"></dst>"
          "<rdata host=\"client.example.com\" comp=\"qsub\" id=\"4711\"></rdata><port>6444</port><ac>enabled</ac></cm>";
}

/** @brief A CRM as a service sends it
 * @return the message
 */
static std::string
crm_message() {
   return "<crm version=\"0.3\"><cs condition=\"access denied\">access denied</cs>"
          "<rdata host=\"client.example.com\" comp=\"qsub\" id=\"4711\"></rdata>"
          "<params>gdi_timeout=60:gdi_retries=0</params></crm>";
}

/** @brief A MIH as the commlib sends it
 * @return the message
 */
static std::string
mih_message() {
   return "<mih version=\"0.1\"><mid>42</mid><dl>1024</dl><df>bin</df><mat>sync</mat><tag>7</tag><rid>41</rid></mih>";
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
   const std::string ccm = "<ccm version=\"0.1\"></ccm>";
   const std::string ccrm = "<ccrm version=\"0.1\"></ccrm>";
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
   const std::string am = "<am version=\"0.1\"><mid>4711</mid></am>";
   const std::string sim = "<sim version=\"0.1\"></sim>";
   const std::string sirm = "<sirm version=\"0.1\"><mid>42</mid><starttime>1700000000</starttime>"
                            "<runtime>3600</runtime><application><messages><brm>3</brm><bwm>4</bwm></messages>"
                            "<connections><noc>5</noc></connections><status>0</status></application>"
                            "<info>qmaster &lt;running&gt;</info></sirm>";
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
 * @brief Run ocs::comm::GeneralHeader::parse() and write its result as one line
 *
 * The parser reads one byte beyond the length (`<=` loop), so the buffer must hold it; the caller in
 * ocs::comm::TcpConnection::read_gmsh() puts a NUL there.
 *
 * @param buffer the bytes, changed by the parser, with at least one byte behind @p length
 * @param length how many
 * @return `ret=<code> dl=<dl> used=<used length>`
 */
static std::string
ocs_test_gmsh_line(unsigned char *buffer, const unsigned long length) {
   ocs::comm::GeneralHeader header;
   header.dl = 4711;   // the parser resets it
   unsigned long used = 4711;
   const int ret = header.parse(buffer, length, used);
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
 * @brief The incremental protocol of ocs::comm::GeneralHeader::parse(): prefixes, damaged bytes, feeding, values
 *        [T21-T25]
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
   // without a buffer the parser refuses and leaves header and used length as they were; a missing header, which
   // the parser refused before CS-3741, cannot be passed any more
   ocs::comm::GeneralHeader header;
   header.dl = 4711;
   unsigned long used = 4711;
   values_ok = header.parse(nullptr, gmsh.size(), used) == CL_RETVAL_PARAMS && header.dl == 4711 && used == 4711 &&
               values_ok;
   CHECK(25, "GMSH: 0, ULONG_MAX, out of range, -1 and a leading space give the pinned dl; no buffer is refused",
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
 * @brief ocs::comm::ConnectMessage::parse() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_cm(unsigned char *buffer, const unsigned long length) {
   ocs::comm::ConnectMessage m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   ocs_test_filled(filled, "df", m.df != CL_CM_DF_UNDEFINED);
   ocs_test_filled(filled, "ct", m.ct != CL_CM_CT_UNDEFINED);
   ocs_test_filled(filled, "ac", m.ac != CL_CM_AC_UNDEFINED);
   ocs_test_filled(filled, "port", m.port != 0);
   ocs_test_filled(filled, "dst", m.dst.has_value());
   ocs_test_filled(filled, "rdata", m.rdata.has_value());
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief ocs::comm::ConnectResponse::parse() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_crm(unsigned char *buffer, const unsigned long length) {
   ocs::comm::ConnectResponse m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   ocs_test_filled(filled, "cs", m.cs_condition != CL_CRM_CS_UNDEFINED);
   ocs_test_filled(filled, "text", m.cs_text.has_value());
   ocs_test_filled(filled, "rdata", m.rdata.has_value());
   ocs_test_filled(filled, "params", m.params.has_value());
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief ocs::comm::MessageInfoHeader::parse() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_mih(unsigned char *buffer, const unsigned long length) {
   ocs::comm::MessageInfoHeader m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   ocs_test_filled(filled, "mid", m.mid != 0);
   ocs_test_filled(filled, "dl", m.dl != 0);
   ocs_test_filled(filled, "df", m.df != CL_MIH_DF_UNDEFINED);
   ocs_test_filled(filled, "mat", m.mat != CL_MIH_MAT_UNDEFINED);
   ocs_test_filled(filled, "tag", m.tag != 0);
   ocs_test_filled(filled, "rid", m.rid != 0);
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief ocs::comm::AckMessage::parse() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_am(unsigned char *buffer, const unsigned long length) {
   ocs::comm::AckMessage m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   ocs_test_filled(filled, "mid", m.mid != 0);
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief The parser of a message that carries nothing but its version, as a matrix line
 * @tparam T the parsed message type, whose parse() is run
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
template<typename T>
static std::string
ocs_test_matrix_version(unsigned char *buffer, const unsigned long length) {
   T m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   return ocs_test_matrix_line(ret, filled);
}

/**
 * @brief ocs::comm::StatusInfo::parse() as a matrix line
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line
 */
static std::string
ocs_test_matrix_sirm(unsigned char *buffer, const unsigned long length) {
   ocs::comm::StatusInfo m;
   const int ret = m.parse(buffer, length);
   std::string filled;
   ocs_test_filled(filled, "v", m.version.has_value());
   ocs_test_filled(filled, "mid", m.mid != 0);
   ocs_test_filled(filled, "start", m.starttime != 0);
   ocs_test_filled(filled, "run", m.runtime != 0);
   ocs_test_filled(filled, "brm", m.application_messages_brm != 0);
   ocs_test_filled(filled, "bwm", m.application_messages_bwm != 0);
   ocs_test_filled(filled, "noc", m.application_connections_noc != 0);
   ocs_test_filled(filled, "status", m.application_status != 0);
   ocs_test_filled(filled, "info", m.info.has_value());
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
   CHECK(31, "matrix: the CM parser refuses every other type, keeping a df it found",
         ocs_test_matrix_row("CM", ocs_test_matrix_cm,
                             {"unknown filled=-", "unknown filled=df", "ok filled=v,df,ct,ac,port,dst,rdata",
                              "unknown filled=-", "unknown filled=-", "unknown filled=-", "unknown filled=-",
                              "unknown filled=-", "unknown filled=-"}));
   CHECK(32, "matrix: the CRM parser accepts every type, reading the version and the rdata of a CM",
         ocs_test_matrix_row("CRM", ocs_test_matrix_crm,
                             {"ok filled=-", "ok filled=v", "ok filled=v,rdata", "ok filled=v,cs,text,rdata,params",
                              "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v"}));
   CHECK(33, "matrix: the MIH parser accepts every type, reading dl, df and mid where they appear",
         ocs_test_matrix_row("MIH", ocs_test_matrix_mih,
                             {"ok filled=dl", "ok filled=v,mid,dl,df,mat,tag,rid", "ok filled=v,df", "ok filled=v",
                              "ok filled=v,mid", "ok filled=v", "ok filled=v,mid", "ok filled=v", "ok filled=v"}));
   CHECK(34, "matrix: the AM parser accepts every type, reading mid where it appears",
         ocs_test_matrix_row("AM", ocs_test_matrix_am,
                             {"ok filled=-", "ok filled=v,mid", "ok filled=v", "ok filled=v", "ok filled=v,mid",
                              "ok filled=v", "ok filled=v,mid", "ok filled=v", "ok filled=v"}));
   const std::vector<std::string> version_only = {"ok filled=-", "ok filled=v", "ok filled=v", "ok filled=v",
                                                  "ok filled=v", "ok filled=v", "ok filled=v", "ok filled=v",
                                                  "ok filled=v"};
   CHECK(35, "matrix: the SIM parser accepts every type, reading the version",
         ocs_test_matrix_row("SIM", ocs_test_matrix_version<ocs::comm::StatusInfoRequest>, version_only));
   CHECK(36, "matrix: the SIRM parser accepts every type, reading mid where it appears",
         ocs_test_matrix_row("SIRM", ocs_test_matrix_sirm,
                             {"ok filled=-", "ok filled=v,mid", "ok filled=v", "ok filled=v", "ok filled=v,mid",
                              "ok filled=v", "ok filled=v,mid,start,run,brm,bwm,noc,status,info", "ok filled=v",
                              "ok filled=v"}));
   CHECK(37, "matrix: the CCM parser accepts every type, reading the version",
         ocs_test_matrix_row("CCM", ocs_test_matrix_version<ocs::comm::CloseRequest>, version_only));
   CHECK(38, "matrix: the CCRM parser accepts every type, reading the version",
         ocs_test_matrix_row("CCRM", ocs_test_matrix_version<ocs::comm::CloseResponse>, version_only));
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
ocs_test_dump(const ocs::comm::ConnectMessage &m) {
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
ocs_test_dump(const ocs::comm::ConnectResponse &m) {
   return "v=" + text(m.version) + " cs=" + std::to_string(m.cs_condition) + " text=" + text(m.cs_text) +
          " formats=" + text(m.formats.c_str()) + " rdata=" + ocs_test_dump(m.rdata) + " params=" + text(m.params);
}

/**
 * @brief Every field of a parsed MIH, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const ocs::comm::MessageInfoHeader &m) {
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
ocs_test_dump(const ocs::comm::AckMessage &m) {
   return "v=" + text(m.version) + " mid=" + std::to_string(m.mid);
}

/**
 * @brief Every field of a parsed SIM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const ocs::comm::StatusInfoRequest &m) {
   return "v=" + text(m.version);
}

/**
 * @brief Every field of a parsed SIRM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const ocs::comm::StatusInfo &m) {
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
ocs_test_dump(const ocs::comm::CloseRequest &m) {
   return "v=" + text(m.version);
}

/**
 * @brief Every field of a parsed CCRM, for comparing two parse results
 * @param m the message
 * @return the fields as one line
 */
static std::string
ocs_test_dump(const ocs::comm::CloseResponse &m) {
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
static ocs::comm::ConnectMessage
ocs_test_stale_cm() {
   ocs::comm::ConnectMessage m;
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
static ocs::comm::ConnectResponse
ocs_test_stale_crm() {
   ocs::comm::ConnectResponse m;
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
static ocs::comm::MessageInfoHeader
ocs_test_stale_mih() {
   ocs::comm::MessageInfoHeader m;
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
static ocs::comm::AckMessage
ocs_test_stale_am() {
   ocs::comm::AckMessage m;
   m.version = "stale";
   m.mid = 1;
   return m;
}

/**
 * @brief A SIRM with every field away from its default, as a value left from an earlier parse
 * @return the message
 */
static ocs::comm::StatusInfo
ocs_test_stale_sirm() {
   ocs::comm::StatusInfo m;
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
 * @param fields the fields as ocs_test_dump() writes them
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
 * @brief Parse every input of a fingerprint scenario into a fresh value and into a reused one and compare
 *
 * Each input is parsed from two fresh copies: by the value parser into a default value and into @p stale, a value
 * with every field set as an earlier parse may have left it. Both must give the same return code, fields and buffer
 * bytes, which shows that no field of an earlier parse survives and that the bytes the parser changes do not depend
 * on the value it fills. That the fresh parse itself is the one of the original parsers is pinned by the
 * fingerprints of T02-T06 and T11-T13.
 *
 * @tparam T the parsed message type
 * @param name the message type, for the printed lines
 * @param message the message as the commlib writes it
 * @param value the parser that fills a value of the caller
 * @param stale a value with every field set, parsed into again
 * @return true if the reused value gives the same result as the fresh one on every input
 */
template<typename T>
static bool
ocs_test_value_reuse(const char *name, const std::string &message, int (*value)(unsigned char *, unsigned long, T &),
                     const T &stale) {
   bool ok = true;
   for (const auto &[what, bytes] : ocs_test_variants(message)) {
      std::vector<unsigned char> fresh_buffer(bytes.begin(), bytes.end());
      fresh_buffer.push_back('\0');
      std::vector<unsigned char> stale_buffer = fresh_buffer;

      T fresh;
      const int fresh_ret = value(fresh_buffer.data(), bytes.size(), fresh);
      const std::string by_fresh = ocs_test_parse_result(fresh_ret, ocs_test_dump(fresh), fresh_buffer);
      T reused = stale;
      const int stale_ret = value(stale_buffer.data(), bytes.size(), reused);
      const std::string by_stale = ocs_test_parse_result(stale_ret, ocs_test_dump(reused), stale_buffer);

      if (verbose || by_stale != by_fresh) {
         printf("   %s%s %s: reused value %s, fresh value %s\n", by_stale == by_fresh ? "" : "DIFF ", name,
                what.c_str(), by_stale.c_str(), by_fresh.c_str());
      }
      ok = by_stale == by_fresh && ok;
   }
   return ok;
}

/**
 * @brief The parameter check of a value parser: no buffer is refused, and the value is reset also then
 * @tparam T the parsed message type
 * @param value the parser that fills a value of the caller
 * @param stale a value with every field set
 * @return true if the parser returns #CL_RETVAL_PARAMS and leaves a default value
 */
template<typename T>
static bool
ocs_test_value_params(int (*value)(unsigned char *, unsigned long, T &), const T &stale) {
   T reused = stale;
   return value(nullptr, 7, reused) == CL_RETVAL_PARAMS && ocs_test_dump(reused) == ocs_test_dump(T{});
}

/**
 * @brief ocs::comm::ConnectMessage::parse() in the form of the other value parsers
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @param[out] message the message parsed into
 * @return what the parser returned
 */
static int
ocs_test_parse_cm(unsigned char *buffer, const unsigned long length, ocs::comm::ConnectMessage &message) {
   return message.parse(buffer, length);
}

/**
 * @brief ocs::comm::ConnectResponse::parse() in the form of the other value parsers
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @param[out] message the message parsed into
 * @return what the parser returned
 */
static int
ocs_test_parse_crm(unsigned char *buffer, const unsigned long length, ocs::comm::ConnectResponse &message) {
   return message.parse(buffer, length);
}

/**
 * @brief ocs::comm::MessageInfoHeader::parse() in the form of the other value parsers
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @param[out] message the header parsed into
 * @return what the parser returned
 */
static int
ocs_test_parse_mih(unsigned char *buffer, const unsigned long length, ocs::comm::MessageInfoHeader &message) {
   return message.parse(buffer, length);
}

/**
 * @brief The parse() of a message class in the form of the other value parsers
 * @tparam T the message class
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @param[out] message the message parsed into
 * @return what the parser returned
 */
template<typename T>
static int
ocs_test_parse_value(unsigned char *buffer, const unsigned long length, T &message) {
   return message.parse(buffer, length);
}

/**
 * @brief A value filled by an earlier parse keeps nothing of before [T41-T48, T50]
 *
 * Runs every input of the fingerprint scenarios T02-T06 and T11-T13 through the parser of each message into a fresh
 * and into a reused value (CS-3741).
 *
 * @return nothing; CHECK records the results
 */
static void
test_value_parsers() {
   const std::string am = "<am version=\"0.1\"><mid>4711</mid></am>";
   const std::string sim = "<sim version=\"0.1\"></sim>";
   const std::string sirm = "<sirm version=\"0.1\"><mid>42</mid><starttime>1700000000</starttime>"
                            "<runtime>3600</runtime><application><messages><brm>3</brm><bwm>4</bwm></messages>"
                            "<connections><noc>5</noc></connections><status>0</status></application>"
                            "<info>qmaster &lt;running&gt;</info></sirm>";
   const std::string ccm = "<ccm version=\"0.1\"></ccm>";
   const std::string ccrm = "<ccrm version=\"0.1\"></ccrm>";

   CHECK(41, "CM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::ConnectMessage>("CM", cm_message(), ocs_test_parse_cm,
                                                         ocs_test_stale_cm()));
   CHECK(42, "CRM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::ConnectResponse>("CRM", crm_message(), ocs_test_parse_crm,
                                                          ocs_test_stale_crm()));
   CHECK(43, "MIH: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::MessageInfoHeader>("MIH", mih_message(), ocs_test_parse_mih,
                                                            ocs_test_stale_mih()));
   CHECK(44, "CCM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::CloseRequest>("CCM", ccm, ocs_test_parse_value<ocs::comm::CloseRequest>,
                                                       ocs_test_stale_version_only<ocs::comm::CloseRequest>()));
   CHECK(45, "CCRM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::CloseResponse>("CCRM", ccrm, ocs_test_parse_value<ocs::comm::CloseResponse>,
                                                        ocs_test_stale_version_only<ocs::comm::CloseResponse>()));
   CHECK(46, "AM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::AckMessage>("AM", am, ocs_test_parse_value<ocs::comm::AckMessage>,
                                                     ocs_test_stale_am()));
   CHECK(47, "SIM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::StatusInfoRequest>(
                 "SIM", sim, ocs_test_parse_value<ocs::comm::StatusInfoRequest>,
                 ocs_test_stale_version_only<ocs::comm::StatusInfoRequest>()));
   CHECK(48, "SIRM: a reused value gives the same code, fields and buffer as a fresh one on every input",
         ocs_test_value_reuse<ocs::comm::StatusInfo>("SIRM", sirm, ocs_test_parse_value<ocs::comm::StatusInfo>,
                                                     ocs_test_stale_sirm()));

   const bool params_ok =
           ocs_test_value_params<ocs::comm::ConnectMessage>(ocs_test_parse_cm, ocs_test_stale_cm()) &&
           ocs_test_value_params<ocs::comm::ConnectResponse>(ocs_test_parse_crm, ocs_test_stale_crm()) &&
           ocs_test_value_params<ocs::comm::MessageInfoHeader>(ocs_test_parse_mih, ocs_test_stale_mih()) &&
           ocs_test_value_params<ocs::comm::CloseRequest>(
                   ocs_test_parse_value<ocs::comm::CloseRequest>,
                   ocs_test_stale_version_only<ocs::comm::CloseRequest>()) &&
           ocs_test_value_params<ocs::comm::CloseResponse>(
                   ocs_test_parse_value<ocs::comm::CloseResponse>,
                   ocs_test_stale_version_only<ocs::comm::CloseResponse>()) &&
           ocs_test_value_params<ocs::comm::AckMessage>(ocs_test_parse_value<ocs::comm::AckMessage>,
                                                        ocs_test_stale_am()) &&
           ocs_test_value_params<ocs::comm::StatusInfoRequest>(
                   ocs_test_parse_value<ocs::comm::StatusInfoRequest>,
                   ocs_test_stale_version_only<ocs::comm::StatusInfoRequest>()) &&
           ocs_test_value_params<ocs::comm::StatusInfo>(ocs_test_parse_value<ocs::comm::StatusInfo>,
                                                        ocs_test_stale_sirm());
   CHECK(50, "without a buffer a value parser returns CL_RETVAL_PARAMS and resets its value", params_ok);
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
       "the CM, CRM, MIH, CCM and CCRM parsers return the same codes and fields for well-formed, "
       "truncated and damaged messages as the parsers did before their results became owned objects",
       {"parse a CM as a client sends it", "parse each message, every prefix of it and every variant with one "
        "byte replaced by one of \"<>/= or removed"},
       "the CM fields are the ones sent; the hash over all parses of each type equals the pinned one",
       {}, {1, 2, 3, 4, 5, 6}, test_connect_messages},
      {"XMLMSG-02", "parses of acknowledgement and status messages (CS-3262)",
       "the AM, SIM and SIRM parsers return the same codes and fields for well-formed, truncated and "
       "damaged messages as the parsers did before their results became owned objects",
       {"parse each message, every prefix of it and every variant with one byte replaced by one of \"<>/= or "
        "removed"},
       "the hash over all parses of each type equals the pinned one",
       {}, {11, 12, 13}, test_status_messages},
      {"XMLMSG-03", "incremental protocol of the GMSH parser (CS-3741)",
       "GeneralHeader::parse() always returns CL_RETVAL_OK and reports with dl and the used length how much of the "
       "header it has seen; it reads one byte beyond the length",
       {"parse every prefix of a GMSH, every variant with one byte replaced by X or removed, each from a fresh copy "
        "with a NUL behind it", "feed the GMSH byte by byte into one buffer and parse it in place after every byte",
        "parse the dl values 0, ULONG_MAX, ULONG_MAX + 1, -1 and \" 7\"; parse without buffer"},
       "return code, dl and used length are the pinned ones",
       {}, {21, 22, 23, 24, 25}, test_gmsh_incremental},
      {"XMLMSG-04", "every parser on every message type (CS-3741)",
       "each message parser, run on a valid message of each of the nine types, returns the "
       "pinned code and fills the pinned fields",
       {"parse a fresh copy of each valid message with each parser"},
       "one line per parser and message type with return code and filled fields equals the pinned one",
       {}, {31, 32, 33, 34, 35, 36, 37, 38}, test_cross_type_matrix},
      {"XMLMSG-05", "value parsers into a reused value (CS-3741)",
       "each value parser gives the same return code, fields and buffer bytes into a value filled by an earlier "
       "parse as into a fresh one, and resets its value also when it refuses a call without buffer",
       {"parse every input of the fingerprint scenarios into a fresh value and into a value with every field set, "
        "each from a fresh copy", "call every value parser without buffer on a value with every field set"},
       "both results of every input are equal; a refused call leaves a default value",
       {}, {41, 42, 43, 44, 45, 46, 47, 48, 50}, test_value_parsers},
   });

   cl_com_cleanup_commlib();
   return ret;
}
