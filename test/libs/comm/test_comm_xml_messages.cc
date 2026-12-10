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
 */

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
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
   cl_com_AM_t *message = nullptr;
   const int ret = cl_xml_parse_AM(buffer, length, &message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " mid=" + std::to_string(message->mid);
   }
   cl_com_free_am_message(&message);
   return line;
}

/** @brief Parse a buffer as a SIM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_sim(unsigned char *buffer, const unsigned long length) {
   cl_com_SIM_t *message = nullptr;
   const int ret = cl_xml_parse_SIM(buffer, length, &message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version);
   }
   cl_com_free_sim_message(&message);
   return line;
}

/** @brief Parse a buffer as a SIRM
 * @param buffer the bytes, changed by the parser
 * @param length how many
 * @return the line of the parse
 */
static std::string
parse_sirm(unsigned char *buffer, const unsigned long length) {
   cl_com_SIRM_t *message = nullptr;
   const int ret = cl_xml_parse_SIRM(buffer, length, &message);
   std::string line = std::to_string(ret);
   if (ret == CL_RETVAL_OK) {
      line += " v=" + text(message->version) + " mid=" + std::to_string(message->mid) +
              " start=" + std::to_string(message->starttime) + " run=" + std::to_string(message->runtime) +
              " brm=" + std::to_string(message->application_messages_brm) +
              " bwm=" + std::to_string(message->application_messages_bwm) +
              " noc=" + std::to_string(message->application_connections_noc) +
              " status=" + std::to_string(message->application_status) + " info=" + text(message->info);
   }
   cl_com_free_sirm_message(&message);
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
                 "server.example.com", "qmaster", 1L, "client.example.com", "qsub", 4711L, 6444L,
                 CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED);
}

/** @brief A CRM as a service sends it
 * @return the message
 */
static std::string
crm_message() {
   return format(CL_CONNECT_RESPONSE_MESSAGE, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                 CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED, "access denied", "client.example.com",
                 "qsub", 4711L, "gdi_timeout=60:gdi_retries=0");
}

/** @brief A MIH as the commlib sends it
 * @return the message
 */
static std::string
mih_message() {
   return format(CL_MIH_MESSAGE, CL_MIH_MESSAGE_VERSION, 42L, 1024L, CL_MIH_MESSAGE_DATA_FORMAT_BIN,
                 CL_MIH_MESSAGE_ACK_TYPE_SYNC, 7L, 41L);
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
   const std::string am = format(CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION, 4711L);
   const std::string sim = format(CL_SIM_MESSAGE, CL_SIM_MESSAGE_VERSION);
   const std::string sirm = format(CL_SIRM_MESSAGE, CL_SIRM_MESSAGE_VERSION, 42L, 1700000000L, 3600L, 3L, 4L, 5L, 0L,
                                   "qmaster &lt;running&gt;");
   CHECK(11, "AM: every prefix and damaged variant parses as before",
         same("AM", fingerprint("AM", am, parse_am), 0x5215383b1651f916ULL));
   CHECK(12, "SIM: every prefix and damaged variant parses as before",
         same("SIM", fingerprint("SIM", sim, parse_sim), 0x67494063ccbb79c4ULL));
   CHECK(13, "SIRM: every prefix and damaged variant parses as before",
         same("SIRM", fingerprint("SIRM", sirm, parse_sirm), 0x5692bb432be0fe26ULL));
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
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr);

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
   });

   cl_com_cleanup_commlib();
   return ret;
}
