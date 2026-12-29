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
 * @brief Unit tests for xml parse in `libs/comm`
 *
 * Also pins the wire format the commlib writes (CS-3741): the bytes of every control message, its computed size
 * against its real length, and what the parsers make of it again.
 */

/*
 * Regression test for CS-2343 (HIGH-COMM-001):
 *   the version helper (then cl_xml_parse_version()) wrote charptr[buffer_length - 1] with no bounds
 *   check; the CM/MIH/... parsers could pass version_begin >= buffer_length,
 *   underflowing the length and handing the helper an out-of-bounds pointer
 *   (pre-auth remote crash). The fix clamps version_begin < buffer_length at
 *   the call sites and hardens the helper.
 *
 * The crafted buffer is placed flush against an unmapped guard page so the
 * out-of-bounds access faults deterministically: pre-fix the parser hands an
 * OOB pointer to the version helper (now ocs::comm::XmlScanner::version()) and strchr() reads the guard page
 * (SIGSEGV); post-fix the clamp skips the call and the parser returns cleanly.
 */

#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>
#include <sys/mman.h>

#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif

#include "comm/cl_commlib.h"
#include "comm/ocs_AckMessage.h"
#include "comm/ocs_CloseMessage.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_StatusMessage.h"
#include "comm/ocs_XmlText.h"

#include "ocs_module_test.h"

/** @brief Run ocs::comm::ConnectMessage::parse() with @p payload placed flush against a guard
 * page, so any read past the buffer end faults deterministically (CS-2343).
 *
 * @param payload  message body bytes (not NUL-terminated on the wire)
 * @param len      number of bytes in @p payload
 * @param msg_out  out: parsed CM message, a default one if no page could be mapped
 * @return the ocs::comm::ConnectMessage::parse() return value
 */
static int parse_cm_at_guard(const char *payload, size_t len, ocs::comm::ConnectMessage &msg_out) {
   const long ps = sysconf(_SC_PAGESIZE);
   char *region = static_cast<char *>(mmap(nullptr, 2 * ps, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
   msg_out = ocs::comm::ConnectMessage{};
   if (region == MAP_FAILED) {
      return CL_RETVAL_MALLOC;
   }
   mprotect(region + ps, ps, PROT_NONE);            // trailing guard page

   char *const buf = region + ps - len;             // last payload byte ends at the boundary
   memcpy(buf, payload, len);

   const int ret = msg_out.parse(reinterpret_cast<unsigned char *>(buf), len);
   munmap(region, 2 * ps);
   return ret;
}

/**
 * @brief A well-formed version attribute is still extracted unchanged [T01].
 * @return nothing; CHECK records the results
 */
static void
test_valid_version() {
   printf("\n--- COMM-XML: valid version attribute ---\n");
   // A valid <port> is required to reach the version-extraction code; the CM is
   // otherwise incomplete, so the parser returns an error - we only assert the
   // version value here, proving the fix preserves valid parsing.
   char ok_buf[] = "<port>1</port><z version=\"9.0\">";
   ocs::comm::ConnectMessage msg;
   [[maybe_unused]] const int ret = msg.parse(reinterpret_cast<unsigned char *>(ok_buf), strlen(ok_buf));
   CHECK(1, "COMM-XML: valid version -> parsed as \"9.0\"", msg.version == "9.0");
}

/**
 * @brief A version attribute ending at the buffer end is rejected without a crash [T02-T03].
 *
 * A valid <port> (to pass the earlier required-field check) is followed by a
 * tag whose body ends exactly at the '=' of a version attribute, so
 * version_begin reaches buffer_length + 1. Pre-fix this hands an OOB pointer
 * to the version helper and faults; post-fix the call is skipped and the
 * parser rejects the message cleanly (reaching these CHECKs == no crash).
 *
 * @return nothing; CHECK records the results
 */
static void
test_version_at_buffer_end() {
   printf("\n--- COMM-XML: version= at buffer end (CS-2343) ---\n");
   const char attack[] = "<port>1</port><z version=";
   ocs::comm::ConnectMessage msg;
   int ret = parse_cm_at_guard(attack, sizeof(attack) - 1, msg);
   CHECK(2, "COMM-XML: version= at end does not crash, rejected cleanly",
         ret == CL_RETVAL_UNKNOWN);
   CHECK(3, "COMM-XML: degenerate version attribute yields no version",
         !msg.version);
}

/**
 * @brief Parse an acknowledgement in the wire form of an AM
 * @param mid the id of the acknowledged message
 * @return the id the parser reads back, or 0 if it parsed nothing
 */
static unsigned long
ocs_test_am_round_trip(const unsigned long mid) {
   char buffer[128];
   const int length = snprintf(buffer, sizeof(buffer), "<am version=\"0.1\"><mid>%lu</mid></am>", mid);
   ocs::comm::AckMessage am;
   const int ret = am.parse(reinterpret_cast<unsigned char *>(buffer), static_cast<unsigned long>(length));
   return ret == CL_RETVAL_OK ? am.mid : 0;
}

/**
 * @brief The id of an acknowledgement is read back with all its digits [T04-T07]
 *
 * Until CS-3445 the parser cut off the last digit: the ACK for message 1 named message 0, the one for message 47
 * named message 4.
 *
 * @return nothing; CHECK records the results
 */
static void
test_am_mid() {
   CHECK(4, "COMM-XML: the ACK of message 1 names message 1", ocs_test_am_round_trip(1) == 1);
   CHECK(5, "COMM-XML: the ACK of message 47 names message 47", ocs_test_am_round_trip(47) == 47);
   CHECK(6, "COMM-XML: the ACK of message 4711 names message 4711", ocs_test_am_round_trip(4711) == 4711);
   CHECK(7, "COMM-XML: the ACK of message 4294967295 names it", ocs_test_am_round_trip(4294967295UL) == 4294967295UL);
}

/** @brief Run ocs::comm::ConnectResponse::parse() with @p payload placed flush against a guard page
 * @param payload  message body bytes (not NUL-terminated on the wire)
 * @param len      number of bytes in @p payload
 * @param msg_out  out: parsed CRM message, a default one if no page could be mapped
 * @return the ocs::comm::ConnectResponse::parse() return value
 */
static int parse_crm_at_guard(const char *payload, size_t len, ocs::comm::ConnectResponse &msg_out) {
   const long ps = sysconf(_SC_PAGESIZE);
   char *region = static_cast<char *>(mmap(nullptr, 2 * ps, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
   msg_out = ocs::comm::ConnectResponse{};
   if (region == MAP_FAILED) {
      return CL_RETVAL_MALLOC;
   }
   mprotect(region + ps, ps, PROT_NONE);            // trailing guard page

   char *const buf = region + ps - len;             // last payload byte ends at the boundary
   memcpy(buf, payload, len);

   const int ret = msg_out.parse(reinterpret_cast<unsigned char *>(buf), len);
   munmap(region, 2 * ps);
   return ret;
}

/**
 * @brief Build a CM as the commlib writes it, with the names taken as they are, and parse it
 * @param dst_host the host of the destination, as it is on the wire
 * @param rdata_host the host of the client, as it is on the wire
 * @param rdata_comp the component name of the client, as it is on the wire
 * @param[out] msg the parsed message, a default one if the parse failed
 * @return the ocs::comm::ConnectMessage::parse() return value
 */
static int
ocs_test_cm_parse(const std::string &dst_host, const std::string &rdata_host, const std::string &rdata_comp,
                  ocs::comm::ConnectMessage &msg) {
   std::string buffer = "<cm version=\"0.4\"><df>bin</df><ct>message</ct><dst host=\"" + dst_host +
                        "\" comp=\"qmaster\" id=\"1\"></dst><rdata host=\"" + rdata_host + "\" comp=\"" +
                        rdata_comp + "\" id=\"4711\"></rdata><port>6444</port><ac>disabled</ac></cm>";
   const int ret = msg.parse(reinterpret_cast<unsigned char *>(buffer.data()),
                             static_cast<unsigned long>(buffer.size()));
   if (ret != CL_RETVAL_OK) {
      msg = ocs::comm::ConnectMessage{};
   }
   return ret;
}

/**
 * @brief Build a CRM as the commlib writes it, with host and parameters taken as they are, and parse it
 * @param rdata_host the host of the service, as it is on the wire
 * @param params the parameters of the service, as they are on the wire
 * @param[out] msg the parsed message, a default one if the parse failed
 * @return the ocs::comm::ConnectResponse::parse() return value
 */
static int
ocs_test_crm_parse(const std::string &rdata_host, const std::string &params, ocs::comm::ConnectResponse &msg) {
   std::string buffer = "<crm version=\"0.3\"><cs condition=\"connected\">ok</cs><rdata host=\"" + rdata_host +
                        "\" comp=\"qmaster\" id=\"1\"></rdata><params>" + params + "</params></crm>";
   const int ret = msg.parse(reinterpret_cast<unsigned char *>(buffer.data()),
                             static_cast<unsigned long>(buffer.size()));
   if (ret != CL_RETVAL_OK) {
      msg = ocs::comm::ConnectResponse{};
   }
   return ret;
}

/**
 * @brief The endpoint fields of a CM are read exactly, an over-long one is refused [T08-T11, T42-T43, T45]
 *
 * Until CS-3574 the parser copied at most 254 characters of a field and left the rest with its closing quote in the
 * buffer; the next field then started at that quote, so comp_name and comp_id were read from the wrong text. Since
 * CS-3743 the names are unescaped and the limit applies to the unescaped name.
 *
 * @return nothing; CHECK records the results
 */
static void
test_cm_field_length() {
   printf("\n--- COMM-XML: endpoint fields of a CM (CS-3574) ---\n");
   ocs::comm::ConnectMessage msg;

   int ret = ocs_test_cm_parse("dsthost", "clienthost", "qsub", msg);
   CHECK(8, "COMM-XML: a CM is parsed into its endpoint fields",
         ret == CL_RETVAL_OK && msg.dst && msg.rdata && msg.dst->comp_host == "dsthost" &&
         msg.dst->comp_name == "qmaster" && msg.dst->comp_id == 1 && msg.rdata->comp_host == "clienthost" &&
         msg.rdata->comp_name == "qsub" && msg.rdata->comp_id == 4711);

   const std::string longest_host(ocs::comm::ENDPOINT_MAX_NAME_LENGTH, 'h');
   ret = ocs_test_cm_parse("dsthost", longest_host, "qsub", msg);
   CHECK(9, "COMM-XML: a host name of ENDPOINT_MAX_NAME_LENGTH characters is read in full",
         ret == CL_RETVAL_OK && msg.rdata && msg.rdata->comp_host == longest_host &&
         msg.rdata->comp_name == "qsub" && msg.rdata->comp_id == 4711);

   const std::string long_host(300, 'h');
   ret = ocs_test_cm_parse("dsthost", long_host, "qsub", msg);
   CHECK(10, "COMM-XML: a CM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);

   const std::string long_comp(300, 'c');
   ret = ocs_test_cm_parse("dsthost", "clienthost", long_comp, msg);
   CHECK(11, "COMM-XML: a CM with a component name of 300 characters is refused", ret != CL_RETVAL_OK);

   // the limit applies to the unescaped name (CS-3743): ENDPOINT_MAX_NAME_LENGTH '&' are 5 times as long on the wire
   std::string escaped_longest;
   for (std::size_t i = 0; i < ocs::comm::ENDPOINT_MAX_NAME_LENGTH; ++i) {
      escaped_longest += "&amp;";
   }
   ret = ocs_test_cm_parse("dsthost", escaped_longest, "qsub", msg);
   CHECK(42, "COMM-XML: a host name of ENDPOINT_MAX_NAME_LENGTH escaped characters is read in full, unescaped",
         ret == CL_RETVAL_OK && msg.rdata &&
         msg.rdata->comp_host == std::string(ocs::comm::ENDPOINT_MAX_NAME_LENGTH, '&') &&
         msg.rdata->comp_name == "qsub" && msg.rdata->comp_id == 4711);
   ret = ocs_test_cm_parse("dsthost", "clienthost", escaped_longest + "&lt;", msg);
   CHECK(43, "COMM-XML: a component name of ENDPOINT_MAX_NAME_LENGTH + 1 escaped characters is refused",
         ret != CL_RETVAL_OK);

   // the parser writes a NUL over a '>' in a name, which ends it there; the raw name keeps the limit (CS-3743)
   ret = ocs_test_cm_parse("dsthost", "h>" + long_host, "qsub", msg);
   const bool long_cut_refused = ret != CL_RETVAL_OK;
   ret = ocs_test_cm_parse("dsthost", "h>xx", "qsub", msg);
   CHECK(45, "COMM-XML: a host name cut at a '>' is refused if it is longer than ENDPOINT_MAX_NAME_LENGTH on the "
         "wire and read up to the '>' otherwise",
         long_cut_refused && ret == CL_RETVAL_OK && msg.rdata && msg.rdata->comp_host == "h" &&
         msg.rdata->comp_name == "qsub" && msg.rdata->comp_id == 4711);
}

/**
 * @brief The fields of a CRM are read exactly, an over-long host is refused, the params are kept in full [T12-T14]
 *
 * Until CS-3574 the parameters were cut at 254 characters and an over-long host shifted the following fields.
 *
 * @return nothing; CHECK records the results
 */
static void
test_crm_field_length() {
   printf("\n--- COMM-XML: fields of a CRM (CS-3574) ---\n");
   ocs::comm::ConnectResponse msg;

   std::string params;
   for (int i = 0; i < 40; i++) {
      params += "param_" + std::to_string(i) + "=value:";
   }
   int ret = ocs_test_crm_parse("servicehost", params, msg);
   CHECK(12, "COMM-XML: the params of a CRM longer than 254 characters are read in full",
         ret == CL_RETVAL_OK && msg.params && *msg.params == params && msg.rdata &&
         msg.rdata->comp_host == "servicehost" && msg.rdata->comp_name == "qmaster" && msg.rdata->comp_id == 1);

   const std::string long_host(300, 'h');
   ret = ocs_test_crm_parse(long_host, "", msg);
   CHECK(13, "COMM-XML: a CRM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);

   // a closing tag at the start of the buffer made the end of the field wrap around; the parser then read past the
   // buffer end - here into the guard page
   const char closing_first[] = "</params><params>gdi_timeout=60";
   ret = parse_crm_at_guard(closing_first, sizeof(closing_first) - 1, msg);
   CHECK(14, "COMM-XML: a CRM starting with a closing tag is parsed without reading past the buffer",
         !msg.params || msg.params->size() < sizeof(closing_first));
}

/** @brief Size of the zero-filled write buffer the writers of a GMSH and its message get in these tests */
static constexpr unsigned long OCS_TEST_WRITE_BUFFER_SIZE = 4096;

/**
 * @brief A text with every byte that is not printable shown as `\xHH`, for a failure message
 * @param text the text, may contain NUL
 * @return the visible form
 */
static std::string
ocs_test_visible(const std::string &text) {
   std::string visible;
   for (const char c : text) {
      const auto byte = static_cast<unsigned char>(c);
      if (byte >= 0x20 && byte < 0x7f) {
         visible.push_back(c);
      } else {
         char hex[8];
         snprintf(hex, sizeof(hex), "\\x%02x", byte);
         visible += hex;
      }
   }
   return visible;
}

/**
 * @brief Compare a text with its expectation and print both if they differ
 * @param what what is compared, for the failure message
 * @param actual the text that came out
 * @param expected the text expected
 * @return true if they are equal
 */
static bool
ocs_test_same_text(const std::string &what, const std::string &actual, const std::string &expected) {
   if (actual != expected) {
      printf("   %s:\n      got      \"%s\"\n      expected \"%s\"\n", what.c_str(), ocs_test_visible(actual).c_str(),
             ocs_test_visible(expected).c_str());
   }
   return actual == expected;
}

/**
 * @brief Compare a number with its expectation and print both if they differ
 * @param what what is compared, for the failure message
 * @param actual the number that came out
 * @param expected the number expected
 * @return true if they are equal
 */
static bool
ocs_test_same_number(const std::string &what, const long long actual, const long long expected) {
   if (actual != expected) {
      printf("   %s: got %lld, expected %lld\n", what.c_str(), actual, expected);
   }
   return actual == expected;
}

/**
 * @brief An endpoint with host, component name and id
 * @param host the host
 * @param name the component name
 * @param id the component id
 * @return the endpoint
 */
static cl_com_endpoint_t
ocs_test_endpoint(const char *host, const char *name, const unsigned long id) {
   cl_com_endpoint_t endpoint;
   endpoint.comp_host = host;
   endpoint.comp_name = name;
   endpoint.comp_id = id;
   return endpoint;
}

/**
 * @brief Compare a parsed endpoint with the one expected
 * @param what what is compared, for the failure message
 * @param actual the parsed endpoint, not set if the parser did not fill it
 * @param expected the endpoint expected
 * @return true if it is set and host, name and id are equal
 */
static bool
ocs_test_same_endpoint(const std::string &what, const std::optional<cl_com_endpoint_t> &actual,
                       const cl_com_endpoint_t &expected) {
   if (!actual) {
      printf("   %s: not set\n", what.c_str());
      return false;
   }
   bool ok = ocs_test_same_text(what + " host", actual->comp_host, expected.comp_host);
   ok = ocs_test_same_text(what + " comp", actual->comp_name, expected.comp_name) && ok;
   ok = ocs_test_same_number(what + " id", static_cast<long long>(actual->comp_id),
                             static_cast<long long>(expected.comp_id)) && ok;
   return ok;
}

/**
 * @brief The bytes a connection sends after a writer of a GMSH and its message: GMSH size plus message size
 * @param buffer the write buffer
 * @param sizes what the writer computed
 * @return the bytes, NULs included
 */
static std::string
ocs_test_sent(const std::vector<unsigned char> &buffer, const ocs::comm::FormatResult &sizes) {
   return {reinterpret_cast<const char *>(buffer.data()), sizes.gmsh_size + sizes.message_size};
}

/**
 * @brief A copy of bytes with a NUL behind them, for a parser, which writes into what it reads
 * @param bytes the bytes
 * @return the copy
 */
static std::vector<unsigned char>
ocs_test_parse_copy(const std::string &bytes) {
   std::vector<unsigned char> copy(bytes.begin(), bytes.end());
   copy.push_back('\0');
   return copy;
}

/** @brief A MIH and the GMSH announcing it, with the bytes and sizes pinned from what the commlib wrote */
struct OcsTestMihCase {
   const char *name;                ///< The value set
   unsigned long mid;               ///< Message id
   unsigned long dl;                ///< Payload length
   cl_xml_mih_data_format_t df;     ///< Data format
   cl_xml_ack_type_t mat;           ///< Acknowledge type
   unsigned long tag;               ///< Tag
   unsigned long rid;               ///< Response id
   const char *gmsh;                ///< The GMSH as written
   const char *mih;                 ///< The MIH as written and sent (strlen())
   unsigned long gmsh_size;         ///< Computed GMSH length
   unsigned long message_size;      ///< Computed MIH length, the dl of the GMSH
   int written;                     ///< Real MIH length
};

/** @brief Minimal, typical and maximal MIH values; ULONG_MAX is written with all its 20 digits (CS-3742) */
static const OcsTestMihCase ocs_test_mih_cases[] = {
   {"min", 0, 0, CL_MIH_DF_BIN, CL_MIH_MAT_NAK, 0, 0, "<gmsh><dl>97</dl></gmsh>",
    "<mih version=\"0.1\"><mid>0</mid><dl>0</dl><df>bin</df><mat>nak</mat><tag>0</tag><rid>0</rid></mih>",
    24, 97, 97},
   {"typical", 42, 1024, CL_MIH_DF_XML, CL_MIH_MAT_ACK, 7, 41, "<gmsh><dl>102</dl></gmsh>",
    "<mih version=\"0.1\"><mid>42</mid><dl>1024</dl><df>xml</df><mat>ack</mat><tag>7</tag><rid>41</rid></mih>",
    25, 102, 102},
   {"max", ULONG_MAX, ULONG_MAX, CL_MIH_DF_SIRM, CL_MIH_MAT_SYNC, ULONG_MAX, ULONG_MAX, "<gmsh><dl>175</dl></gmsh>",
    "<mih version=\"0.1\"><mid>18446744073709551615</mid><dl>18446744073709551615</dl><df>sirm</df><mat>sync</mat>"
    "<tag>18446744073709551615</tag><rid>18446744073709551615</rid></mih>",
    25, 175, 175},
};

/**
 * @brief The MIH of a case
 * @param c the values
 * @return the header with the values of @p c
 */
static ocs::comm::MessageInfoHeader
ocs_test_mih_of(const OcsTestMihCase &c) {
   ocs::comm::MessageInfoHeader mih;
   mih.mid = c.mid;
   mih.dl = c.dl;
   mih.df = c.df;
   mih.mat = c.mat;
   mih.tag = c.tag;
   mih.rid = c.rid;
   return mih;
}

/**
 * @brief Write a MIH as the commlib does: GMSH first, then the MIH into the same buffer
 * @param c the values
 * @param[out] sizes what ocs::comm::MessageInfoHeader::format_with_gmsh() computed
 * @param[out] gmsh the GMSH bytes as sent (computed GMSH size)
 * @param[out] mih the MIH bytes as sent (strlen())
 * @param[out] written what ocs::comm::MessageInfoHeader::format() returned
 * @return what ocs::comm::MessageInfoHeader::format_with_gmsh() returned
 */
static int
ocs_test_write_mih(const OcsTestMihCase &c, ocs::comm::FormatResult &sizes, std::string &gmsh, std::string &mih,
                   int &written) {
   std::vector<unsigned char> buffer(OCS_TEST_WRITE_BUFFER_SIZE, 0);
   const ocs::comm::MessageInfoHeader header = ocs_test_mih_of(c);
   const int ret = header.format_with_gmsh(buffer.data(), buffer.size(), sizes);
   gmsh.assign(reinterpret_cast<const char *>(buffer.data()), sizes.gmsh_size);
   written = header.format(buffer.data(), buffer.size());
   mih = reinterpret_cast<const char *>(buffer.data());
   return ret;
}

/**
 * @brief Write every MIH case and compare bytes and sizes with the pinned ones
 * @param[out] gmsh_ok whether every GMSH is the pinned one
 * @param[out] bytes_ok whether every MIH is the pinned one
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_mih(bool &gmsh_ok, bool &bytes_ok, bool &size_ok) {
   gmsh_ok = bytes_ok = size_ok = true;
   for (const OcsTestMihCase &c : ocs_test_mih_cases) {
      const std::string what = std::string("MIH ") + c.name;
      ocs::comm::FormatResult sizes;
      std::string gmsh;
      std::string mih;
      int written = 0;
      const int ret = ocs_test_write_mih(c, sizes, gmsh, mih, written);
      gmsh_ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && gmsh_ok;
      gmsh_ok = ocs_test_same_text(what + " GMSH", gmsh, c.gmsh) && gmsh_ok;
      bytes_ok = ocs_test_same_text(what, mih, c.mih) && bytes_ok;
      size_ok = ocs_test_same_number(what + " gmsh_size", static_cast<long long>(sizes.gmsh_size),
                                     static_cast<long long>(c.gmsh_size)) && size_ok;
      size_ok = ocs_test_same_number(what + " gmsh_written", sizes.gmsh_written,
                                     static_cast<long long>(c.gmsh_size)) && size_ok;
      size_ok = ocs_test_same_number(what + " message_size (dl)", static_cast<long long>(sizes.message_size),
                                     static_cast<long long>(c.message_size)) && size_ok;
      size_ok = ocs_test_same_number(what + " message_written", sizes.message_written, -1) && size_ok;
      size_ok = ocs_test_same_number(what + " written", written, c.written) && size_ok;
      size_ok = ocs_test_same_number(what + " sent", static_cast<long long>(mih.size()), c.written) && size_ok;
   }
}

/** @brief A CM and its GMSH, with the bytes and sizes pinned from what the commlib wrote */
struct OcsTestCmCase {
   const char *name;                   ///< The value set
   cl_xml_data_format_t df;            ///< Data format
   cl_xml_connection_type_t ct;        ///< Connection type
   cl_xml_connection_autoclose_t ac;   ///< Autoclose
   const char *dst_host;               ///< dst host
   const char *dst_comp;               ///< dst component name
   unsigned long dst_id;               ///< dst component id
   const char *rdata_host;             ///< rdata host
   const char *rdata_comp;             ///< rdata component name
   unsigned long rdata_id;             ///< rdata component id
   unsigned long port;                 ///< Service port
   const char *wire;                   ///< GMSH and CM as written
   unsigned long padding;              ///< NULs sent behind them, computed minus real length
   unsigned long gmsh_size;            ///< Computed GMSH length
   unsigned long message_size;         ///< Computed CM length
   int written;                        ///< Real CM length
};

/**
 * @brief CM value sets: undefined enums, empty names, typical, ULONG_MAX, names with XML characters - escaped since
 *        CS-3743
 */
static const OcsTestCmCase ocs_test_cm_cases[] = {
   {"undefined", CL_CM_DF_UNDEFINED, CL_CM_CT_UNDEFINED, CL_CM_AC_UNDEFINED, "", "", 0, "", "", 0, 0,
    "<gmsh><dl>136</dl></gmsh><cm version=\"0.4\"><df></df><ct></ct><dst host=\"\" comp=\"\" id=\"0\"></dst>"
    "<rdata host=\"\" comp=\"\" id=\"0\"></rdata><port>0</port><ac></ac></cm>", 0, 25, 136, 136},
   {"min", CL_CM_DF_XML, CL_CM_CT_STREAM, CL_CM_AC_DISABLED, "", "", 0, "", "", 0, 0,
    "<gmsh><dl>153</dl></gmsh><cm version=\"0.4\"><df>xml</df><ct>stream</ct><dst host=\"\" comp=\"\" id=\"0\"></dst>"
    "<rdata host=\"\" comp=\"\" id=\"0\"></rdata><port>0</port><ac>disabled</ac></cm>", 0, 25, 153, 153},
   {"typical", CL_CM_DF_BIN, CL_CM_CT_MESSAGE, CL_CM_AC_ENABLED, "server.example.com", "qmaster", 1,
    "client.example.com", "qsub", 4711, 6444,
    "<gmsh><dl>206</dl></gmsh><cm version=\"0.4\"><df>bin</df><ct>message</ct>"
    "<dst host=\"server.example.com\" comp=\"qmaster\" id=\"1\"></dst>"
    "<rdata host=\"client.example.com\" comp=\"qsub\" id=\"4711\"></rdata><port>6444</port><ac>enabled</ac></cm>",
    0, 25, 206, 206},
   {"max", CL_CM_DF_XML, CL_CM_CT_STREAM, CL_CM_AC_DISABLED, "h", "c", ULONG_MAX, "r", "q", ULONG_MAX, ULONG_MAX,
    "<gmsh><dl>214</dl></gmsh><cm version=\"0.4\"><df>xml</df><ct>stream</ct>"
    "<dst host=\"h\" comp=\"c\" id=\"18446744073709551615\"></dst>"
    "<rdata host=\"r\" comp=\"q\" id=\"18446744073709551615\"></rdata>"
    "<port>18446744073709551615</port><ac>disabled</ac></cm>", 0, 25, 214, 214},
   {"escaped names", CL_CM_DF_BIN, CL_CM_CT_MESSAGE, CL_CM_AC_ENABLED, "a&b", "<x>", 2, "c\"d", "e'f", 3, 1,
    "<gmsh><dl>185</dl></gmsh><cm version=\"0.4\"><df>bin</df><ct>message</ct>"
    "<dst host=\"a&amp;b\" comp=\"&lt;x&gt;\" id=\"2\"></dst><rdata host=\"c&quot;d\" comp=\"e&apos;f\" id=\"3\">"
    "</rdata><port>1</port><ac>enabled</ac></cm>", 0, 25, 185, 185},
};

/**
 * @brief The CM of a case
 * @param c the values
 * @return the message with the values of @p c, both endpoints set
 */
static ocs::comm::ConnectMessage
ocs_test_cm_of(const OcsTestCmCase &c) {
   ocs::comm::ConnectMessage cm;
   cm.df = c.df;
   cm.ct = c.ct;
   cm.ac = c.ac;
   cm.port = c.port;
   cm.dst = ocs_test_endpoint(c.dst_host, c.dst_comp, c.dst_id);
   cm.rdata = ocs_test_endpoint(c.rdata_host, c.rdata_comp, c.rdata_id);
   return cm;
}

/**
 * @brief Write a CM case into a zero-filled buffer
 * @param c the values
 * @param[out] buffer the write buffer
 * @param[out] sizes what ocs::comm::ConnectMessage::format() computed and wrote
 * @return what ocs::comm::ConnectMessage::format() returned
 */
static int
ocs_test_write_cm(const OcsTestCmCase &c, std::vector<unsigned char> &buffer, ocs::comm::FormatResult &sizes) {
   buffer.assign(OCS_TEST_WRITE_BUFFER_SIZE, 0);
   return ocs_test_cm_of(c).format(buffer.data(), buffer.size(), sizes);
}

/**
 * @brief Compare the computed and written sizes of a GMSH and its message with the pinned ones
 * @param what the case, for the failure message
 * @param sizes what the writer computed and wrote
 * @param gmsh_size the pinned GMSH size, which is also its real length in every case
 * @param message_size the pinned computed message size
 * @param written the pinned real message length
 * @return true if all are equal
 */
static bool
ocs_test_same_sizes(const std::string &what, const ocs::comm::FormatResult &sizes, const unsigned long gmsh_size,
                    const unsigned long message_size, const int written) {
   bool ok = ocs_test_same_number(what + " gmsh_size", static_cast<long long>(sizes.gmsh_size),
                                  static_cast<long long>(gmsh_size));
   ok = ocs_test_same_number(what + " gmsh_written", sizes.gmsh_written, static_cast<long long>(gmsh_size)) && ok;
   ok = ocs_test_same_number(what + " message_size (dl)", static_cast<long long>(sizes.message_size),
                             static_cast<long long>(message_size)) && ok;
   ok = ocs_test_same_number(what + " message_written", sizes.message_written, written) && ok;
   return ok;
}

/**
 * @brief Write every CM case and compare bytes and sizes with the pinned ones
 * @param[out] bytes_ok whether every GMSH and CM, and the NULs sent behind them, are the pinned ones
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_cm(bool &bytes_ok, bool &size_ok) {
   bytes_ok = size_ok = true;
   for (const OcsTestCmCase &c : ocs_test_cm_cases) {
      const std::string what = std::string("CM ") + c.name;
      std::vector<unsigned char> buffer;
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_write_cm(c, buffer, sizes);
      bytes_ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && bytes_ok;
      bytes_ok = ocs_test_same_text(what, ocs_test_sent(buffer, sizes),
                                    std::string(c.wire) + std::string(c.padding, '\0')) && bytes_ok;
      size_ok = ocs_test_same_sizes(what, sizes, c.gmsh_size, c.message_size, c.written) && size_ok;
   }
}

/** @brief A CRM and its GMSH, with the bytes and sizes pinned from what the commlib wrote */
struct OcsTestCrmCase {
   const char *name;                  ///< The value set
   cl_xml_connection_status_t status; ///< Condition
   const char *text;             ///< Status text
   const char *host;             ///< rdata host
   const char *comp;             ///< rdata component name
   unsigned long id;             ///< rdata component id
   const char *params;           ///< Parameters, not escaped
   const char *wire;             ///< GMSH and CRM as written
   unsigned long padding;        ///< NULs sent behind them, computed minus real length
   unsigned long gmsh_size;      ///< Computed GMSH length
   unsigned long message_size;   ///< Computed CRM length
   int written;                  ///< Real CRM length
};

/**
 * @brief CRM value sets: typical, ULONG_MAX, XML characters - escaped in the status text, the host, the
 *        component name (since CS-3743) and the params (`\n` as `&#x0D;`, `\r` as `&#x0A;`, the table is swapped)
 *
 * The "min" set writes the condition "connected" since CS-3741, the writer refuses an undefined condition; the
 * former bytes with an empty condition are parsed in ocs_test_round_trip_crm() instead.
 */
static const OcsTestCrmCase ocs_test_crm_cases[] = {
   {"min", CL_CRM_CS_CONNECTED, "", "", "", 0, "",
    "<gmsh><dl>111</dl></gmsh><crm version=\"0.3\"><cs condition=\"connected\"></cs><rdata host=\"\" comp=\"\" "
    "id=\"0\"></rdata><params></params></crm>", 0, 25, 111, 111},
   {"typical", CL_CRM_CS_CONNECTED, "ok", "server.example.com", "qmaster", 1,
    "gdi_timeout=60:gdi_retries=0",
    "<gmsh><dl>166</dl></gmsh><crm version=\"0.3\"><cs condition=\"connected\">ok</cs>"
    "<rdata host=\"server.example.com\" comp=\"qmaster\" id=\"1\"></rdata><params>gdi_timeout=60:gdi_retries=0"
    "</params></crm>", 0, 25, 166, 166},
   {"max", CL_CRM_CS_DENIED, "denied", "h", "q", ULONG_MAX, "p",
    "<gmsh><dl>143</dl></gmsh><crm version=\"0.3\"><cs condition=\"access denied\">denied</cs>"
    "<rdata host=\"h\" comp=\"q\" id=\"18446744073709551615\"></rdata><params>p</params></crm>", 0, 25, 143, 143},
   {"special", CL_CRM_CS_NOT_READY, "not <ready>", "s&t", "<q>", 5,
    "a&b<c>d\"e'f\ng\rh\ti",
    "<gmsh><dl>204</dl></gmsh><crm version=\"0.3\"><cs condition=\"service not ready\">not &lt;ready&gt;</cs>"
    "<rdata host=\"s&amp;t\" comp=\"&lt;q&gt;\" id=\"5\"></rdata>"
    "<params>a&amp;b&lt;c&gt;d&quot;e&apos;f&#x0D;g&#x0A;h&#x09;i</params></crm>", 0, 25, 204, 204},
};

/**
 * @brief A CRM with every field the writer needs set
 * @param status the condition
 * @param text the status text
 * @param rdata the service
 * @param params the parameters, not escaped
 * @return the message
 */
static ocs::comm::ConnectResponse
ocs_test_crm_of(const cl_xml_connection_status_t status, const char *text, const cl_com_endpoint_t &rdata,
                const char *params) {
   ocs::comm::ConnectResponse crm;
   crm.cs_condition = status;
   crm.cs_text = text;
   crm.rdata = rdata;
   crm.params = params;
   return crm;
}

/**
 * @brief Write a CRM into a zero-filled buffer
 * @param status the condition
 * @param text the status text
 * @param rdata the service
 * @param params the parameters, not escaped
 * @param[out] buffer the write buffer
 * @param[out] sizes what ocs::comm::ConnectResponse::format() computed and wrote
 * @return what ocs::comm::ConnectResponse::format() returned
 */
static int
ocs_test_write_crm(const cl_xml_connection_status_t status, const char *text, const cl_com_endpoint_t &rdata,
                   const char *params, std::vector<unsigned char> &buffer, ocs::comm::FormatResult &sizes) {
   buffer.assign(OCS_TEST_WRITE_BUFFER_SIZE, 0);
   return ocs_test_crm_of(status, text, rdata, params).format(buffer.data(), buffer.size(), sizes);
}

/**
 * @brief Write every CRM case and compare bytes and sizes with the pinned ones
 * @param[out] bytes_ok whether every GMSH and CRM, and the NULs sent behind them, are the pinned ones
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_crm(bool &bytes_ok, bool &size_ok) {
   bytes_ok = size_ok = true;
   for (const OcsTestCrmCase &c : ocs_test_crm_cases) {
      const std::string what = std::string("CRM ") + c.name;
      std::vector<unsigned char> buffer;
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_write_crm(c.status, c.text, ocs_test_endpoint(c.host, c.comp, c.id), c.params, buffer,
                                         sizes);
      bytes_ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && bytes_ok;
      bytes_ok = ocs_test_same_text(what, ocs_test_sent(buffer, sizes),
                                    std::string(c.wire) + std::string(c.padding, '\0')) && bytes_ok;
      size_ok = ocs_test_same_sizes(what, sizes, c.gmsh_size, c.message_size, c.written) && size_ok;
   }
}

/**
 * @brief Compare a payload with the pinned bytes and sizes
 *
 * The payload has the computed size. Where the real text is shorter, only the text and the NUL vsnprintf() wrote
 * behind it are compared; the rest of the payload is what the allocation left there.
 *
 * @param what the case, for the failure message
 * @param payload the payload
 * @param written what the writer reported as the real length
 * @param expected the pinned text
 * @param computed the pinned computed size
 * @param[in,out] bytes_ok cleared if the bytes differ
 * @param[in,out] size_ok cleared if a size differs
 * @return nothing
 */
static void
ocs_test_check_payload(const std::string &what, const ocs::ByteBuffer &payload, const int written,
                       const std::string &expected, const unsigned long computed, bool &bytes_ok, bool &size_ok) {
   size_ok = ocs_test_same_number(what + " computed size", static_cast<long long>(payload.size()),
                                  static_cast<long long>(computed)) && size_ok;
   size_ok = ocs_test_same_number(what + " written", written, static_cast<long long>(expected.size())) && size_ok;
   if (payload.size() == expected.size()) {
      bytes_ok = ocs_test_same_text(what, std::string(payload.data(), payload.size()), expected) && bytes_ok;
   } else if (payload.size() > expected.size()) {
      bytes_ok = ocs_test_same_text(what, std::string(payload.data(), expected.size() + 1),
                                    expected + std::string(1, '\0')) && bytes_ok;
   } else {
      bytes_ok = ocs_test_same_text(what, std::string(payload.data(), payload.size()), expected) && bytes_ok;
   }
}

/** @brief An AM with its bytes and computed size pinned from the format the writer used before CS-3741 */
struct OcsTestAmCase {
   unsigned long mid;        ///< The acknowledged id
   const char *wire;         ///< The text written
   unsigned long computed;   ///< Computed size, the payload size
};

/** @brief AM value sets: 0, typical, ULONG_MAX (written and sized with 20 digits) */
static const OcsTestAmCase ocs_test_am_cases[] = {
   {0, "<am version=\"0.1\"><mid>0</mid></am>", 35},
   {4711, "<am version=\"0.1\"><mid>4711</mid></am>", 38},
   {ULONG_MAX, "<am version=\"0.1\"><mid>18446744073709551615</mid></am>", 54},
};

/**
 * @brief Write every AM case and compare bytes and sizes with the pinned ones
 * @param[out] bytes_ok whether every text is the pinned one
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_am(bool &bytes_ok, bool &size_ok) {
   bytes_ok = size_ok = true;
   for (const OcsTestAmCase &c : ocs_test_am_cases) {
      int written = -1;
      ocs::comm::AckMessage am;
      am.mid = c.mid;
      const ocs::ByteBuffer payload = am.format(&written);
      ocs_test_check_payload("AM " + std::to_string(c.mid), payload, written, c.wire, c.computed, bytes_ok, size_ok);
   }
}

/**
 * @brief Write SIM, CCM and CCRM and compare bytes and sizes with the pinned ones
 * @param[out] sim_ok whether the SIM is the pinned one
 * @param[out] ccm_ok whether the CCM is the pinned one
 * @param[out] ccrm_ok whether the CCRM is the pinned one
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_version_only(bool &sim_ok, bool &ccm_ok, bool &ccrm_ok, bool &size_ok) {
   sim_ok = ccm_ok = ccrm_ok = size_ok = true;
   int written = -1;
   ocs::ByteBuffer payload = ocs::comm::StatusInfoRequest{}.format(&written);
   ocs_test_check_payload("SIM", payload, written, "<sim version=\"0.1\"></sim>", 25, sim_ok, size_ok);
   written = -1;
   payload = ocs::comm::CloseRequest{}.format(&written);
   ocs_test_check_payload("CCM", payload, written, "<ccm version=\"0.1\"></ccm>", 25, ccm_ok, size_ok);
   written = -1;
   payload = ocs::comm::CloseResponse{}.format(&written);
   ocs_test_check_payload("CCRM", payload, written, "<ccrm version=\"0.1\"></ccrm>", 27, ccrm_ok, size_ok);
   // the writers do not need the length pointer
   size_ok = ocs_test_same_number("SIM without length",
                                  static_cast<long long>(ocs::comm::StatusInfoRequest{}.format().size()), 25) &&
             size_ok;
}

/** @brief A SIRM with its bytes and computed size pinned from the format string of ocs::comm::StatusInfo */
struct OcsTestSirmCase {
   const char *name;           ///< The value set
   unsigned long value;        ///< mid, starttime, runtime, brm, bwm, noc and status are value + 0 ... value + 6
   bool same_value;            ///< all seven are value instead
   const char *info;           ///< Info text, not escaped
   const char *wire;           ///< The text written
   unsigned long computed;     ///< Computed size, the payload size
};

/** @brief SIRM value sets: zeros and empty info, ULONG_MAX, all XML characters in the info (escaped) */
static const OcsTestSirmCase ocs_test_sirm_cases[] = {
   {"min", 0, true, "",
    "<sirm version=\"0.1\"><mid>0</mid><starttime>0</starttime><runtime>0</runtime><application><messages>"
    "<brm>0</brm><bwm>0</bwm></messages><connections><noc>0</noc></connections><status>0</status></application>"
    "<info></info></sirm>", 225},
   {"max", ULONG_MAX, true, "x",
    "<sirm version=\"0.1\"><mid>18446744073709551615</mid><starttime>18446744073709551615</starttime>"
    "<runtime>18446744073709551615</runtime><application><messages><brm>18446744073709551615</brm>"
    "<bwm>18446744073709551615</bwm></messages><connections><noc>18446744073709551615</noc></connections>"
    "<status>18446744073709551615</status></application><info>x</info></sirm>", 359},
   {"special", 1, false, "a&b<c>d\"e'f\ng\rh\ti",
    "<sirm version=\"0.1\"><mid>1</mid><starttime>2</starttime><runtime>3</runtime><application><messages>"
    "<brm>4</brm><bwm>5</bwm></messages><connections><noc>6</noc></connections><status>7</status></application>"
    "<info>a&amp;b&lt;c&gt;d&quot;e&apos;f&#x0D;g&#x0A;h&#x09;i</info></sirm>", 277},
};

/**
 * @brief The seven numbers of a SIRM case
 * @param c the case
 * @param i which, 0 for mid ... 6 for status
 * @return the number
 */
static unsigned long
ocs_test_sirm_value(const OcsTestSirmCase &c, const unsigned long i) {
   return c.same_value ? c.value : c.value + i;
}

/**
 * @brief A status answer with the given fields, as the commlib fills one before it writes it
 * @param numbers mid, starttime, runtime, brm, bwm, noc and status
 * @param info the info text, not escaped; nullptr leaves the info unset
 * @return the message
 */
static ocs::comm::StatusInfo
ocs_test_sirm_of(const std::array<unsigned long, 7> &numbers, const char *info) {
   ocs::comm::StatusInfo sirm;
   sirm.mid = numbers[0];
   sirm.starttime = numbers[1];
   sirm.runtime = numbers[2];
   sirm.application_messages_brm = numbers[3];
   sirm.application_messages_bwm = numbers[4];
   sirm.application_connections_noc = numbers[5];
   sirm.application_status = numbers[6];
   if (info != nullptr) {
      sirm.info = info;
   }
   return sirm;
}

/** @brief The typical SIRM, as qping gets it */
static const char *const OCS_TEST_SIRM_TYPICAL =
   "<sirm version=\"0.1\"><mid>42</mid><starttime>1700000000</starttime><runtime>3600</runtime><application>"
   "<messages><brm>3</brm><bwm>4</bwm></messages><connections><noc>5</noc></connections><status>1</status>"
   "</application><info>qmaster running</info></sirm>";

/**
 * @brief Write every SIRM case and compare bytes and sizes with the pinned ones
 * @param[out] bytes_ok whether every text is the pinned one
 * @param[out] size_ok whether every computed and real size is the pinned one
 * @return nothing
 */
static void
ocs_test_wire_sirm(bool &bytes_ok, bool &size_ok) {
   bytes_ok = size_ok = true;
   ocs::ByteBuffer payload;
   int written = -1;
   int ret = ocs_test_sirm_of({42, 1700000000, 3600, 3, 4, 5, 1}, "qmaster running").format(payload, &written);
   bytes_ok = ocs_test_same_number("SIRM typical ret", ret, CL_RETVAL_OK) && bytes_ok;
   ocs_test_check_payload("SIRM typical", payload, written, OCS_TEST_SIRM_TYPICAL, 253, bytes_ok, size_ok);
   for (const OcsTestSirmCase &c : ocs_test_sirm_cases) {
      const std::string what = std::string("SIRM ") + c.name;
      written = -1;
      const ocs::comm::StatusInfo sirm =
         ocs_test_sirm_of({ocs_test_sirm_value(c, 0), ocs_test_sirm_value(c, 1), ocs_test_sirm_value(c, 2),
                           ocs_test_sirm_value(c, 3), ocs_test_sirm_value(c, 4), ocs_test_sirm_value(c, 5),
                           ocs_test_sirm_value(c, 6)}, c.info);
      ret = sirm.format(payload, &written);
      bytes_ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && bytes_ok;
      ocs_test_check_payload(what, payload, written, c.wire, c.computed, bytes_ok, size_ok);
   }
}

/**
 * @brief Every control message is written byte for byte as its format string defines it [T15-T23]
 *
 * The expectations are written from the format strings, not produced by the writers. Values: 0 and empty names,
 * typical values, ULONG_MAX - written with all its 20 digits since CS-3742 - and the XML special characters.
 *
 * @return nothing; CHECK records the results
 */
static void
test_wire_bytes() {
   printf("\n--- COMM-XML: wire bytes of the control messages (CS-3741) ---\n");
   bool gmsh_ok = false;
   bool mih_ok = false;
   bool cm_ok = false;
   bool crm_ok = false;
   bool size_ok = false;
   ocs_test_wire_mih(gmsh_ok, mih_ok, size_ok);
   ocs_test_wire_cm(cm_ok, size_ok);
   ocs_test_wire_crm(crm_ok, size_ok);
   // the GMSH in front of a CM or CRM is part of their pinned bytes
   CHECK(15, "COMM-XML: the GMSH in front of a MIH, CM and CRM is written as pinned", gmsh_ok && cm_ok && crm_ok);
   CHECK(16, "COMM-XML: the MIH is written as pinned for min, typical and max values", mih_ok);
   CHECK(17, "COMM-XML: the CM is written as pinned, host and component names escaped (CS-3743)", cm_ok);
   CHECK(18, "COMM-XML: the CRM is written as pinned, status text, host, component name and params escaped "
             "(CS-3743)", crm_ok);
   bool am_ok = false;
   ocs_test_wire_am(am_ok, size_ok);
   CHECK(19, "COMM-XML: the AM is written as pinned for 0, 4711 and ULONG_MAX", am_ok);
   bool sim_ok = false;
   bool ccm_ok = false;
   bool ccrm_ok = false;
   ocs_test_wire_version_only(sim_ok, ccm_ok, ccrm_ok, size_ok);
   CHECK(20, "COMM-XML: the SIM is written as pinned", sim_ok);
   bool sirm_ok = false;
   ocs_test_wire_sirm(sirm_ok, size_ok);
   CHECK(21, "COMM-XML: the SIRM is written as pinned, the info escaped", sirm_ok);
   CHECK(22, "COMM-XML: the CCM is written as pinned", ccm_ok);
   CHECK(23, "COMM-XML: the CCRM is written as pinned", ccrm_ok);
}

/**
 * @brief Write a CM or CRM that its writer must refuse, and check that nothing was written
 * @param what the case, for the failure message
 * @param message the message
 * @return true if the writer returned #CL_RETVAL_PARAMS, left the buffer untouched and reported no sizes
 */
template<typename T>
static bool
ocs_test_refused(const std::string &what, const T &message) {
   std::vector<unsigned char> buffer(OCS_TEST_WRITE_BUFFER_SIZE, 0);
   ocs::comm::FormatResult sizes;
   sizes.gmsh_size = 4711;   // the writer resets it
   const int ret = message.format(buffer.data(), buffer.size(), sizes);
   bool ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_PARAMS);
   ok = ocs_test_same_number(what + " first byte", buffer[0], 0) && ok;
   ok = ocs_test_same_number(what + " gmsh_size", static_cast<long long>(sizes.gmsh_size), 0) && ok;
   ok = ocs_test_same_number(what + " gmsh_written", sizes.gmsh_written, -1) && ok;
   ok = ocs_test_same_number(what + " message_written", sizes.message_written, -1) && ok;
   return ok;
}

/**
 * @brief The writers of CM and CRM refuse a message they cannot write completely (CS-3741)
 *
 * The endpoints, the status text and the parameters were references or pointers the callers always set before
 * CS-3741; now they are optional members. The condition was a string, now it is the enum value, of which
 * #CL_CRM_CS_UNDEFINED and values out of range have no string.
 *
 * @return true if every such message is refused and nothing written
 */
static bool
ocs_test_refused_cm_crm() {
   bool ok = true;
   ocs::comm::ConnectMessage cm = ocs_test_cm_of(ocs_test_cm_cases[2]);
   cm.dst.reset();
   ok = ocs_test_refused("CM without dst", cm) && ok;
   cm = ocs_test_cm_of(ocs_test_cm_cases[2]);
   cm.rdata.reset();
   ok = ocs_test_refused("CM without rdata", cm) && ok;

   const cl_com_endpoint_t service = ocs_test_endpoint("server.example.com", "qmaster", 1);
   for (const int status : {0, static_cast<int>(CL_CRM_CS_UNDEFINED), 7}) {
      ok = ocs_test_refused("CRM condition " + std::to_string(status),
                            ocs_test_crm_of(static_cast<cl_xml_connection_status_t>(status), "ok", service, "")) &&
           ok;
   }
   ocs::comm::ConnectResponse crm = ocs_test_crm_of(CL_CRM_CS_CONNECTED, "ok", service, "");
   crm.cs_text.reset();
   ok = ocs_test_refused("CRM without text", crm) && ok;
   crm = ocs_test_crm_of(CL_CRM_CS_CONNECTED, "ok", service, "");
   crm.rdata.reset();
   ok = ocs_test_refused("CRM without rdata", crm) && ok;
   crm = ocs_test_crm_of(CL_CRM_CS_CONNECTED, "ok", service, "");
   crm.params.reset();
   ok = ocs_test_refused("CRM without params", crm) && ok;
   return ok;
}

/**
 * @brief The computed size of every control message against its real length, and the error codes [T24-T31, T44]
 *
 * The two agree for every value set. Until CS-3742 they differed for numbers above LONG_MAX: the size counted the
 * `%lu` digits, the text had the `%ld` form `-1`.
 *
 * @return nothing; CHECK records the results
 */
static void
test_wire_sizes() {
   printf("\n--- COMM-XML: computed size against the written length (CS-3741) ---\n");
   bool gmsh_ok = false;
   bool bytes_ok = false;
   bool size_ok = false;
   ocs_test_wire_mih(gmsh_ok, bytes_ok, size_ok);
   CHECK(24, "COMM-XML: MIH: GMSH dl is the computed size, and it is the real length also for ULONG_MAX",
         size_ok);
   ocs_test_wire_cm(bytes_ok, size_ok);
   CHECK(25, "COMM-XML: CM: the computed size is the real length, also for ULONG_MAX", size_ok);
   ocs_test_wire_crm(bytes_ok, size_ok);
   CHECK(26, "COMM-XML: CRM: the computed size is the real length, also for ULONG_MAX", size_ok);
   ocs_test_wire_am(bytes_ok, size_ok);
   CHECK(27, "COMM-XML: AM: the payload size is the real length, also for ULONG_MAX", size_ok);
   bool sim_ok = false;
   bool ccm_ok = false;
   bool ccrm_ok = false;
   ocs_test_wire_version_only(sim_ok, ccm_ok, ccrm_ok, size_ok);
   CHECK(28, "COMM-XML: SIM, CCM, CCRM: the payload size is the real length", size_ok);
   ocs_test_wire_sirm(bytes_ok, size_ok);
   CHECK(29, "COMM-XML: SIRM: the payload size is the real length, also for ULONG_MAX", size_ok);

   // a buffer one byte short of message, GMSH and NUL is refused before anything is written
   bool overflow_ok = true;
   const OcsTestCmCase &cm = ocs_test_cm_cases[2];
   for (const unsigned long spare : {0UL, 1UL}) {
      const std::string what = "CM in a buffer of size + " + std::to_string(spare);
      std::vector<unsigned char> buffer(cm.gmsh_size + cm.message_size + spare, 0);
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_cm_of(cm).format(buffer.data(), buffer.size(), sizes);
      overflow_ok = ocs_test_same_number(what, ret, spare == 0 ? CL_RETVAL_STREAM_BUFFER_OVERFLOW : CL_RETVAL_OK) &&
                    overflow_ok;
      overflow_ok = ocs_test_same_number(what + " first byte", buffer[0], spare == 0 ? 0 : '<') && overflow_ok;
      overflow_ok = ocs_test_same_number(what + " message_size", static_cast<long long>(sizes.message_size),
                                         static_cast<long long>(cm.message_size)) && overflow_ok;
   }
   const OcsTestCrmCase &crm = ocs_test_crm_cases[1];
   for (const unsigned long spare : {0UL, 1UL}) {
      const std::string what = "CRM in a buffer of size + " + std::to_string(spare);
      std::vector<unsigned char> buffer(crm.gmsh_size + crm.message_size + spare, 0);
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_crm_of(crm.status, crm.text, ocs_test_endpoint(crm.host, crm.comp, crm.id),
                                      crm.params).format(buffer.data(), buffer.size(), sizes);
      overflow_ok = ocs_test_same_number(what, ret, spare == 0 ? CL_RETVAL_STREAM_BUFFER_OVERFLOW : CL_RETVAL_OK) &&
                    overflow_ok;
      overflow_ok = ocs_test_same_number(what + " first byte", buffer[0], spare == 0 ? 0 : '<') && overflow_ok;
   }
   // the MIH and its GMSH are checked one by one, each against the whole buffer
   const OcsTestMihCase &mih = ocs_test_mih_cases[1];
   for (const unsigned long spare : {0UL, 1UL}) {
      const std::string what = "MIH in a buffer of size + " + std::to_string(spare);
      std::vector<unsigned char> buffer(mih.message_size + spare, 0);
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_mih_of(mih).format_with_gmsh(buffer.data(), buffer.size(), sizes);
      overflow_ok = ocs_test_same_number(what, ret, spare == 0 ? CL_RETVAL_STREAM_BUFFER_OVERFLOW : CL_RETVAL_OK) &&
                    overflow_ok;
      overflow_ok = ocs_test_same_number(what + " gmsh_written", sizes.gmsh_written,
                                         spare == 0 ? -1 : static_cast<long long>(mih.gmsh_size)) && overflow_ok;
   }
   CHECK(30, "COMM-XML: CM, CRM and the GMSH of a MIH need size + 1 bytes, else STREAM_BUFFER_OVERFLOW and nothing "
             "written", overflow_ok);

   ocs::ByteBuffer untouched;
   int written = -1;
   const int ret = ocs_test_sirm_of({1, 2, 3, 4, 5, 6, 7}, nullptr).format(untouched, &written);
   CHECK(31, "COMM-XML: a SIRM without info text is refused with CL_RETVAL_PARAMS, nothing written",
         ret == CL_RETVAL_PARAMS && untouched.size() == 0 && written == -1);

   CHECK(44, "COMM-XML: a CM without dst or rdata and a CRM with an undefined condition or without text, rdata or "
             "params are refused with CL_RETVAL_PARAMS, nothing written", ocs_test_refused_cm_crm());
}

/**
 * @brief Parse the MIH cases and every data format and acknowledge type back
 * @return true if every parse gives the pinned fields
 */
static bool
ocs_test_round_trip_mih() {
   bool ok = true;
   // the numbers come back, ULONG_MAX included; a dl above the commlib limit is refused, as it was not before
   // CS-3742, when %ld wrote it as -1 and the parser read 0
   const OcsTestMihCase at_limit = {"max ids, dl at the limit", ULONG_MAX, ocs::comm::MAX_MESSAGE_LENGTH,
                                    CL_MIH_DF_BIN, CL_MIH_MAT_ACK, ULONG_MAX, ULONG_MAX, "", "", 0, 0, 0};
   std::vector<OcsTestMihCase> cases(std::begin(ocs_test_mih_cases), std::end(ocs_test_mih_cases));
   cases.push_back(at_limit);
   for (const OcsTestMihCase &c : cases) {
      const std::string what = std::string("MIH ") + c.name;
      ocs::comm::FormatResult sizes;
      std::string gmsh;
      std::string mih;
      int written = 0;
      ocs_test_write_mih(c, sizes, gmsh, mih, written);
      std::vector<unsigned char> copy = ocs_test_parse_copy(mih);
      ocs::comm::MessageInfoHeader parsed;
      const int ret = parsed.parse(copy.data(), mih.size());
      if (c.dl > ocs::comm::MAX_MESSAGE_LENGTH) {
         ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR) && ok;
         continue;
      }
      ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && ok;
      ok = ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.1") && ok;
      ok = ocs_test_same_number(what + " mid", static_cast<long long>(parsed.mid),
                                static_cast<long long>(c.mid)) && ok;
      ok = ocs_test_same_number(what + " dl", static_cast<long long>(parsed.dl),
                                static_cast<long long>(c.dl)) && ok;
      ok = ocs_test_same_number(what + " df", parsed.df, c.df) && ok;
      ok = ocs_test_same_number(what + " mat", parsed.mat, c.mat) && ok;
      ok = ocs_test_same_number(what + " tag", static_cast<long long>(parsed.tag),
                                static_cast<long long>(c.tag)) && ok;
      ok = ocs_test_same_number(what + " rid", static_cast<long long>(parsed.rid),
                                static_cast<long long>(c.rid)) && ok;
   }

   // cm and crm are written, but not read back - the parser does not know them
   const std::pair<cl_xml_mih_data_format_t, cl_xml_mih_data_format_t> formats[] = {
      {CL_MIH_DF_UNDEFINED, CL_MIH_DF_UNDEFINED}, {CL_MIH_DF_BIN, CL_MIH_DF_BIN}, {CL_MIH_DF_XML, CL_MIH_DF_XML},
      {CL_MIH_DF_AM, CL_MIH_DF_AM}, {CL_MIH_DF_SIM, CL_MIH_DF_SIM}, {CL_MIH_DF_SIRM, CL_MIH_DF_SIRM},
      {CL_MIH_DF_CCM, CL_MIH_DF_CCM}, {CL_MIH_DF_CCRM, CL_MIH_DF_CCRM}, {CL_MIH_DF_CM, CL_MIH_DF_UNDEFINED},
      {CL_MIH_DF_CRM, CL_MIH_DF_UNDEFINED},
   };
   const std::pair<cl_xml_ack_type_t, cl_xml_ack_type_t> acks[] = {
      {CL_MIH_MAT_UNDEFINED, CL_MIH_MAT_UNDEFINED}, {CL_MIH_MAT_NAK, CL_MIH_MAT_NAK}, {CL_MIH_MAT_ACK, CL_MIH_MAT_ACK},
      {CL_MIH_MAT_SYNC, CL_MIH_MAT_SYNC},
   };
   for (const auto &[df, expected_df] : formats) {
      for (const auto &[mat, expected_mat] : acks) {
         const std::string what = std::string("MIH df=") + ocs::comm::mih_data_format_name(df) + " mat=" +
                                  ocs::comm::ack_type_name(mat);
         std::vector<unsigned char> buffer(OCS_TEST_WRITE_BUFFER_SIZE, 0);
         ocs::comm::MessageInfoHeader header;
         header.mid = 1;
         header.dl = 2;
         header.df = df;
         header.mat = mat;
         header.tag = 3;
         header.rid = 4;
         const int written = header.format(buffer.data(), buffer.size());
         ocs::comm::MessageInfoHeader parsed;
         const int ret = parsed.parse(buffer.data(), static_cast<unsigned long>(written));
         ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && ok;
         ok = ocs_test_same_number(what + " df", parsed.df, expected_df) &&
              ocs_test_same_number(what + " mat", parsed.mat, expected_mat) && parsed.mid == 1 && parsed.dl == 2 &&
              parsed.tag == 3 && parsed.rid == 4 && ok;
      }
   }
   return ok;
}

/** @brief A host or component name with every XML special character, written escaped and read back unchanged */
static const char *const OCS_TEST_SPECIAL_NAME = "a&b<c>d\"e'f\ng\rh\ti";

/**
 * @brief Parse the CM cases back as the service reads them: the computed number of bytes behind the GMSH
 *
 * Also a CM with every XML special character in all four names, which come back unchanged since CS-3743.
 *
 * @return true if every parse gives the pinned fields
 */
static bool
ocs_test_round_trip_cm() {
   bool ok = true;
   const OcsTestCmCase all_special = {"all special names", CL_CM_DF_XML, CL_CM_CT_STREAM, CL_CM_AC_DISABLED,
                                      OCS_TEST_SPECIAL_NAME, OCS_TEST_SPECIAL_NAME, 8, OCS_TEST_SPECIAL_NAME,
                                      OCS_TEST_SPECIAL_NAME, 9, 6444, "", 0, 0, 0, 0};
   std::vector<OcsTestCmCase> cases(std::begin(ocs_test_cm_cases), std::end(ocs_test_cm_cases));
   cases.push_back(all_special);
   for (const OcsTestCmCase &c : cases) {
      const std::string what = std::string("CM ") + c.name;
      std::vector<unsigned char> buffer;
      ocs::comm::FormatResult sizes;
      ocs_test_write_cm(c, buffer, sizes);
      const std::string sent = ocs_test_sent(buffer, sizes).substr(sizes.gmsh_size);
      std::vector<unsigned char> copy = ocs_test_parse_copy(sent);
      ocs::comm::ConnectMessage parsed;
      const int ret = parsed.parse(copy.data(), sent.size());
      // undefined data format, connection type and autoclose are written as empty strings and refused
      const bool undefined = c.df == CL_CM_DF_UNDEFINED;
      ok = ocs_test_same_number(what + " ret", ret, undefined ? CL_RETVAL_UNKNOWN : CL_RETVAL_OK) && ok;
      if (undefined) {
         continue;
      }
      // ULONG_MAX is read back as ULONG_MAX
      ok = ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.4") && ok;
      ok = ocs_test_same_number(what + " df", parsed.df, c.df) && ok;
      ok = ocs_test_same_number(what + " ct", parsed.ct, c.ct) && ok;
      ok = ocs_test_same_number(what + " ac", parsed.ac, c.ac) && ok;
      ok = ocs_test_same_number(what + " port", static_cast<long long>(parsed.port),
                                static_cast<long long>(c.port)) && ok;
      ok = ocs_test_same_endpoint(what + " dst", parsed.dst, ocs_test_endpoint(c.dst_host, c.dst_comp, c.dst_id)) &&
           ok;
      ok = ocs_test_same_endpoint(what + " rdata", parsed.rdata,
                                  ocs_test_endpoint(c.rdata_host, c.rdata_comp, c.rdata_id)) && ok;
   }
   return ok;
}

/**
 * @brief Parse a CRM as the client reads it and compare the fields
 * @param what the case, for the failure message
 * @param sent the CRM as it is on the wire, without its GMSH
 * @param text the status text expected
 * @param cs the condition expected
 * @param expected_rdata the endpoint expected
 * @param expected_params the parameters expected, unescaped by the parser since CS-3743, nullptr: not set
 * @return true if the parse gives these fields
 */
static bool
ocs_test_parse_one_crm(const std::string &what, const std::string &sent, const char *text,
                       const cl_xml_connection_status_t cs, const cl_com_endpoint_t &expected_rdata,
                       const char *expected_params) {
   std::vector<unsigned char> copy = ocs_test_parse_copy(sent);
   ocs::comm::ConnectResponse parsed;
   const int ret = parsed.parse(copy.data(), sent.size());
   bool ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK);
   ok = ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.3") && ok;
   ok = ocs_test_same_number(what + " cs", parsed.cs_condition, cs) && ok;
   ok = ocs_test_same_text(what + " text", parsed.cs_text.value_or("null"), text) && ok;
   ok = ocs_test_same_endpoint(what + " rdata", parsed.rdata, expected_rdata) && ok;
   ok = ocs_test_same_text(what + " params", parsed.params.value_or("null"),
                           expected_params == nullptr ? "null" : expected_params) && ok;
   ok = ocs_test_same_text(what + " formats", parsed.formats, "not supported") && ok;
   return ok;
}

/**
 * @brief Write a CRM, parse it back as the client reads it and compare the fields
 * @param what the case, for the failure message
 * @param status the condition written, and expected back
 * @param text the status text written
 * @param rdata the service written
 * @param params the parameters written, not escaped
 * @param expected_rdata the endpoint expected
 * @param expected_params the parameters expected, unescaped by the parser since CS-3743, nullptr: not set
 * @return true if the writer succeeds and the parse gives these fields
 */
static bool
ocs_test_round_trip_one_crm(const std::string &what, const cl_xml_connection_status_t status, const char *text,
                            const cl_com_endpoint_t &rdata, const char *params,
                            const cl_com_endpoint_t &expected_rdata, const char *expected_params) {
   std::vector<unsigned char> buffer;
   ocs::comm::FormatResult sizes;
   const int ret = ocs_test_write_crm(status, text, rdata, params, buffer, sizes);
   bool ok = ocs_test_same_number(what + " write", ret, CL_RETVAL_OK);
   const std::string sent = ocs_test_sent(buffer, sizes).substr(sizes.gmsh_size);
   return ocs_test_parse_one_crm(what, sent, text, status, expected_rdata, expected_params) && ok;
}

/**
 * @brief Parse CRMs back: every condition, empty values, ULONG_MAX and XML special characters
 * @return true if every parse gives the pinned fields
 */
static bool
ocs_test_round_trip_crm() {
   const cl_com_endpoint_t service = ocs_test_endpoint("server.example.com", "qmaster", 1);
   // every condition is written as its pinned string and read back as the value it was written from
   const std::pair<cl_xml_connection_status_t, const char *> conditions[] = {
      {CL_CRM_CS_CONNECTED, "connected"},
      {CL_CRM_CS_DENIED, "access denied"},
      {CL_CRM_CS_ENDPOINT_NOT_UNIQUE, "endpoint not unique"},
      {CL_CRM_CS_UNSUPPORTED, "unsupported data format"},
      {CL_CRM_CS_NOT_READY, "service not ready"},
   };
   bool ok = true;
   for (const auto &[cs, condition] : conditions) {
      const std::string what = std::string("CRM ") + condition;
      std::vector<unsigned char> buffer;
      ocs::comm::FormatResult sizes;
      const int ret = ocs_test_write_crm(cs, "ok", service, "gdi_timeout=60:gdi_retries=0", buffer, sizes);
      const std::string sent = ocs_test_sent(buffer, sizes).substr(sizes.gmsh_size);
      ok = ocs_test_same_number(what + " write", ret, CL_RETVAL_OK) && ok;
      ok = ocs_test_same_text(what + " wire", sent,
                              std::string("<crm version=\"0.3\"><cs condition=\"") + condition +
                              "\">ok</cs><rdata host=\"server.example.com\" comp=\"qmaster\" id=\"1\"></rdata>"
                              "<params>gdi_timeout=60:gdi_retries=0</params></crm>") && ok;
      ok = ocs_test_parse_one_crm(what, sent, "ok", cs, service, "gdi_timeout=60:gdi_retries=0") && ok;
   }
   // an unknown condition is read as undefined; it cannot be written
   ok = ocs_test_parse_one_crm("CRM bogus",
                               "<crm version=\"0.3\"><cs condition=\"bogus\">ok</cs>"
                               "<rdata host=\"server.example.com\" comp=\"qmaster\" id=\"1\"></rdata>"
                               "<params>gdi_timeout=60:gdi_retries=0</params></crm>",
                               "ok", CL_CRM_CS_UNDEFINED, service, "gdi_timeout=60:gdi_retries=0") && ok;
   // the bytes the writer produced for an empty condition before CS-3741: empty params leave the field unset
   ok = ocs_test_parse_one_crm("CRM min",
                               "<crm version=\"0.3\"><cs condition=\"\"></cs><rdata host=\"\" comp=\"\" id=\"0\">"
                               "</rdata><params></params></crm>",
                               "", CL_CRM_CS_UNDEFINED, ocs_test_endpoint("", "", 0), nullptr) && ok;
   // ULONG_MAX is read back as ULONG_MAX
   ok = ocs_test_round_trip_one_crm("CRM max", CL_CRM_CS_DENIED, "denied", ocs_test_endpoint("h", "q", ULONG_MAX),
                                    "p", ocs_test_endpoint("h", "q", ULONG_MAX), "p") && ok;
   // status text, host, component name and params come back unchanged, the parser unescapes them (CS-3743)
   const cl_com_endpoint_t special_service = ocs_test_endpoint(OCS_TEST_SPECIAL_NAME, OCS_TEST_SPECIAL_NAME, 5);
   ok = ocs_test_round_trip_one_crm("CRM special", CL_CRM_CS_DENIED, OCS_TEST_SPECIAL_NAME, special_service,
                                    OCS_TEST_SPECIAL_NAME, special_service, OCS_TEST_SPECIAL_NAME) && ok;
   // escaping touches neither ':' nor '=', so special characters in names and values keep the parameter syntax
   const char *const special_params = "a&b=<1>:c\"d=e'f\ng\rh\ti";
   ok = ocs_test_round_trip_one_crm("CRM special params", CL_CRM_CS_CONNECTED, "ok", service, special_params,
                                    service, special_params) && ok;
   return ok;
}

/**
 * @brief Parse the AM cases back from their real text
 * @return true if every parse gives the pinned fields
 */
static bool
ocs_test_round_trip_am() {
   bool ok = true;
   for (const OcsTestAmCase &c : ocs_test_am_cases) {
      const std::string what = "AM " + std::to_string(c.mid);
      int written = -1;
      ocs::comm::AckMessage am;
      am.mid = c.mid;
      const ocs::ByteBuffer payload = am.format(&written);
      std::vector<unsigned char> copy = ocs_test_parse_copy(std::string(payload.data(), written));
      ocs::comm::AckMessage parsed;
      const int ret = parsed.parse(copy.data(), static_cast<unsigned long>(written));
      ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && ok;
      ok = ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.1") &&
           ocs_test_same_number(what + " mid", static_cast<long long>(parsed.mid), static_cast<long long>(c.mid)) &&
           ok;
   }
   return ok;
}

/**
 * @brief Write a message that carries nothing but its version and parse it back
 * @tparam T the message class, whose format() writes and whose parse() reads
 * @param what the message type, for the failure message
 * @return true if the parse succeeds with version "0.1"
 */
template<typename T>
static bool
ocs_test_round_trip_version(const std::string &what) {
   const ocs::ByteBuffer payload = T{}.format();
   std::vector<unsigned char> copy = ocs_test_parse_copy(std::string(payload.data(), payload.size()));
   T parsed;
   const int ret = parsed.parse(copy.data(), payload.size());
   return ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) &&
          ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.1");
}

/**
 * @brief Parse the typical SIRM and the SIRM cases back from their real text
 * @return true if every parse gives the pinned fields
 */
static bool
ocs_test_round_trip_sirm() {
   struct Expected {
      const char *name;          ///< The value set
      unsigned long values[7];   ///< mid, starttime, runtime, brm, bwm, noc, status as read back
      const char *info;          ///< Info as read back, unescaped
      unsigned long in[7];       ///< What is written
      const char *info_in;       ///< Info written
   };
   // ULONG_MAX is read back as ULONG_MAX; the info is unescaped by the parser
   const Expected cases[] = {
      {"typical", {42, 1700000000, 3600, 3, 4, 5, 1}, "qmaster running", {42, 1700000000, 3600, 3, 4, 5, 1},
       "qmaster running"},
      {"min", {0, 0, 0, 0, 0, 0, 0}, "", {0, 0, 0, 0, 0, 0, 0}, ""},
      {"max", {ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX}, "x",
       {ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX, ULONG_MAX}, "x"},
      {"special", {1, 2, 3, 4, 5, 6, 7}, "a&b<c>d\"e'f\ng\rh\ti", {1, 2, 3, 4, 5, 6, 7}, "a&b<c>d\"e'f\ng\rh\ti"},
   };
   bool ok = true;
   for (const Expected &c : cases) {
      const std::string what = std::string("SIRM ") + c.name;
      ocs::ByteBuffer payload;
      int written = -1;
      const int format_ret = ocs_test_sirm_of({c.in[0], c.in[1], c.in[2], c.in[3], c.in[4], c.in[5], c.in[6]},
                                              c.info_in).format(payload, &written);
      ok = ocs_test_same_number(what + " format ret", format_ret, CL_RETVAL_OK) && ok;
      std::vector<unsigned char> copy = ocs_test_parse_copy(std::string(payload.data(), written));
      ocs::comm::StatusInfo parsed;
      const int ret = parsed.parse(copy.data(), static_cast<unsigned long>(written));
      ok = ocs_test_same_number(what + " ret", ret, CL_RETVAL_OK) && ok;
      const unsigned long got[7] = {parsed.mid, parsed.starttime, parsed.runtime, parsed.application_messages_brm,
                                    parsed.application_messages_bwm, parsed.application_connections_noc,
                                    parsed.application_status};
      for (std::size_t i = 0; i < 7; ++i) {
         ok = ocs_test_same_number(what + " value " + std::to_string(i), static_cast<long long>(got[i]),
                                   static_cast<long long>(c.values[i])) && ok;
      }
      ok = ocs_test_same_text(what + " version", parsed.version.value_or("null"), "0.1") && ok;
      ok = ocs_test_same_text(what + " info", parsed.info.value_or("null"), c.info) && ok;
   }
   return ok;
}

/** @brief A plain string and its pinned XML form */
struct OcsTestEscape {
   const char *plain;     ///< The string
   const char *escaped;   ///< What ocs::comm::XmlText::escape() makes of it
};

/** @brief Escapes pinned from the table in ocs_XmlText.cc - `\n` and `\r` are swapped there on purpose */
static const OcsTestEscape ocs_test_escapes[] = {
   {"", ""},
   {"plain text", "plain text"},
   {"&", "&amp;"},
   {"<", "&lt;"},
   {">", "&gt;"},
   {"\"", "&quot;"},
   {"'", "&apos;"},
   {"\n", "&#x0D;"},
   {"\r", "&#x0A;"},
   {"\t", "&#x09;"},
   {"a&b<c>d\"e'f\ng\rh\ti", "a&amp;b&lt;c&gt;d&quot;e&apos;f&#x0D;g&#x0A;h&#x09;i"},
   {"&amp;", "&amp;amp;"},
};

/**
 * @brief Every control message comes back from its parser with the fields it was written with [T32-T37]
 *
 * ULONG_MAX included (CS-3742), XML special characters in CM and CRM names, the CRM status text and the CRM params
 * included (CS-3743). Except where today's code loses them, which is pinned: df `cm` and `crm` are read as
 * undefined, a CM with undefined enums is refused.
 *
 * @return nothing; CHECK records the results
 */
static void
test_round_trip() {
   printf("\n--- COMM-XML: parse(write(x)) (CS-3741) ---\n");
   CHECK(32, "COMM-XML: MIH round trip, every df and mat; a dl above the limit is refused", ocs_test_round_trip_mih());
   CHECK(33, "COMM-XML: CM round trip, names with XML special characters unchanged", ocs_test_round_trip_cm());
   CHECK(34, "COMM-XML: CRM round trip, every condition; status text, names and params with XML special characters "
             "unchanged", ocs_test_round_trip_crm());
   CHECK(35, "COMM-XML: AM round trip", ocs_test_round_trip_am());
   CHECK(36, "COMM-XML: SIM, CCM and CCRM round trip",
         ocs_test_round_trip_version<ocs::comm::StatusInfoRequest>("SIM") &&
         ocs_test_round_trip_version<ocs::comm::CloseRequest>("CCM") &&
         ocs_test_round_trip_version<ocs::comm::CloseResponse>("CCRM"));
   CHECK(37, "COMM-XML: SIRM round trip, the info unescaped", ocs_test_round_trip_sirm());
}

/**
 * @brief The XML escapes: pinned forms, the round trip, and how stray text is decoded [T38-T39]
 * @return nothing; CHECK records the results
 */
static void
test_escapes() {
   printf("\n--- COMM-XML: XML escapes (CS-3741) ---\n");
   bool round_trip_ok = true;
   for (const OcsTestEscape &e : ocs_test_escapes) {
      std::string escaped;
      std::string plain;
      const int ret_to = ocs::comm::XmlText::escape(e.plain, escaped);
      const int ret_from = ocs::comm::XmlText::unescape(escaped.c_str(), plain);
      const std::string what = "escape of \"" + ocs_test_visible(e.plain) + "\"";
      round_trip_ok = ocs_test_same_number(what + " ret", ret_to, CL_RETVAL_OK) && round_trip_ok;
      round_trip_ok = ocs_test_same_number(what + " ret back", ret_from, CL_RETVAL_OK) && round_trip_ok;
      round_trip_ok = ocs_test_same_text(what, escaped, e.escaped) && round_trip_ok;
      round_trip_ok = ocs_test_same_text(what + " back", plain, e.plain) && round_trip_ok;
   }
   CHECK(38, "COMM-XML: every special character is escaped as pinned and comes back", round_trip_ok);

   // decoding on its own: the swapped \n/\r entries, an unknown entity and a lone & lose their &
   const OcsTestEscape decodes[] = {
      {"\r", "&#x0A;"}, {"\n", "&#x0D;"}, {"foo;", "&foo;"}, {"", "&"}, {"a", "a&"}, {"&", "&amp;"},
      {"<lt;", "&&lt;lt;"},
   };
   bool decode_ok = true;
   for (const OcsTestEscape &d : decodes) {
      std::string plain;
      ocs::comm::XmlText::unescape(d.escaped, plain);
      decode_ok = ocs_test_same_text("decode of \"" + std::string(d.escaped) + "\"", plain, d.plain) && decode_ok;
   }
   std::string unused;
   decode_ok = ocs::comm::XmlText::unescape(nullptr, unused) == CL_RETVAL_PARAMS &&
               ocs::comm::XmlText::escape(nullptr, unused) == CL_RETVAL_PARAMS && decode_ok;
   CHECK(39, "COMM-XML: &#x0A; decodes to \\r, &#x0D; to \\n, an unknown & is dropped, nullptr is refused", decode_ok);
}

/**
 * @brief The df and mat strings of every enum value and of values out of range [T40-T41]
 *
 * The out of range values stay within the range of the enum types (no fixed underlying type): 0 and 15 for the
 * data format, 0 and 7 for the acknowledge type.
 *
 * @return nothing; CHECK records the results
 */
static void
test_mih_strings() {
   printf("\n--- COMM-XML: df and mat strings (CS-3741) ---\n");
   const std::pair<int, const char *> formats[] = {
      {0, "undefined"}, {CL_MIH_DF_UNDEFINED, "undefined"}, {CL_MIH_DF_BIN, "bin"}, {CL_MIH_DF_XML, "xml"},
      {CL_MIH_DF_AM, "am"}, {CL_MIH_DF_SIM, "sim"}, {CL_MIH_DF_SIRM, "sirm"}, {CL_MIH_DF_CCM, "ccm"},
      {CL_MIH_DF_CCRM, "ccrm"}, {CL_MIH_DF_CM, "cm"}, {CL_MIH_DF_CRM, "crm"}, {15, "undefined"},
   };
   bool df_ok = true;
   for (const auto &[value, expected] : formats) {
      df_ok = ocs_test_same_text("df " + std::to_string(value),
                                 ocs::comm::mih_data_format_name(static_cast<cl_xml_mih_data_format_t>(value)),
                                 expected) &&
              df_ok;
   }
   CHECK(40, "COMM-XML: ocs::comm::mih_data_format_name() for every value, out of range is \"undefined\"", df_ok);
   const std::pair<int, const char *> acks[] = {
      {0, "undefined"}, {CL_MIH_MAT_UNDEFINED, "undefined"}, {CL_MIH_MAT_NAK, "nak"}, {CL_MIH_MAT_ACK, "ack"},
      {CL_MIH_MAT_SYNC, "sync"}, {7, "undefined"},
   };
   bool mat_ok = true;
   for (const auto &[value, expected] : acks) {
      mat_ok = ocs_test_same_text("mat " + std::to_string(value),
                                  ocs::comm::ack_type_name(static_cast<cl_xml_ack_type_t>(value)), expected) &&
               mat_ok;
   }
   CHECK(41, "COMM-XML: ocs::comm::ack_type_name() for every value, out of range is \"undefined\"", mat_ok);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   cl_com_setup_commlib(CL_NO_THREAD);

   int ret = ocs::module_test::run(argc, argv, {
      {"XML-01", "version attribute of a commlib message",
       "ocs::comm::ConnectMessage::parse() extracts a well-formed version attribute unchanged",
       {"parse a CM message with <port> and version=\"9.0\""},
       "the parsed version is \"9.0\"",
       {}, {1}, test_valid_version},
      {"XML-02", "version attribute at the buffer end (CS-2343)",
       "a version attribute whose value would start past the buffer end is rejected without an "
       "out-of-bounds read",
       {"place a CM message ending in \"version=\" flush against an unmapped guard page",
        "parse it"},
       "the parser returns CL_RETVAL_UNKNOWN without a crash and yields no version",
       {}, {2, 3}, test_version_at_buffer_end},
      {"XML-03", "id of an acknowledgement (CS-3445)",
       "ocs::comm::AckMessage::parse() reads back the id of the acknowledged message with all its digits",
       {"format AMs for the ids 1, 47, 4711 and 4294967295 in their wire form", "parse them"},
       "every parsed id equals the id that was formatted",
       {}, {4, 5, 6, 7}, test_am_mid},
      {"XML-04", "endpoint fields of a connect message (CS-3574)",
       "ocs::comm::ConnectMessage::parse() reads host, component name and id of both endpoints exactly and refuses "
       "a field longer than a host name may be",
       {"format CMs as the commlib sends them: short names, a host of ENDPOINT_MAX_NAME_LENGTH characters, a host and "
        "a component name of 300 characters", "the longest host and one name longer, made of escaped characters",
        "parse them"},
       "the short and the longest host are read exactly, also escaped (CS-3743), the CMs with a longer field are "
       "refused, also one cut at a '>' whose raw form is longer",
       {}, {8, 9, 10, 11, 42, 43, 45}, test_cm_field_length},
      {"XML-05", "fields of a connect response (CS-3574)",
       "ocs::comm::ConnectResponse::parse() keeps parameters of any length and refuses a host longer than a host "
       "name may be",
       {"format a CRM with parameters of more than 254 characters", "format a CRM with a host of 300 characters",
        "parse them", "parse a CRM starting with </params> flush against an unmapped guard page"},
       "the parameters and the endpoint come back exactly, the CRM with the long host is refused, a CRM starting "
       "with a closing tag is parsed without reading past its end",
       {}, {12, 13, 14}, test_crm_field_length},
      {"XML-06", "wire bytes of the control messages (CS-3741)",
       "the writers put GMSH, MIH, CM, CRM, AM, SIM, SIRM, CCM and CCRM on the wire byte for byte as the format "
       "strings define them; CM and CRM names, the CRM status text and params and the SIRM info are escaped "
       "(CS-3743)",
       {"write every message with 0 and empty names, typical values and ULONG_MAX, the CRM params and SIRM info "
        "with & < > \" ' \\n \\r \\t, the CM and CRM names and the CRM status text with XML characters",
        "compare the bytes sent with the ones written from the format strings"},
       "every message is the pinned text; ULONG_MAX is written with all its 20 digits (CS-3742), no NULs are sent "
       "behind a message",
       {}, {15, 16, 17, 18, 19, 20, 21, 22, 23}, test_wire_bytes},
      {"XML-07", "computed size against the written length (CS-3741)",
       "the size every writer computes from the *_SIZE constant equals what it writes; a buffer too small is "
       "refused",
       {"write every message and compare the computed size, the GMSH dl and the snprintf() result",
        "write CM, CRM and the GMSH of a MIH into a buffer of exactly size and of size + 1 bytes",
        "write a SIRM without info text", "write a CM without dst or rdata, a CRM with an undefined condition or "
        "without text, rdata or params"},
       "sizes as pinned: equal for all values, ULONG_MAX included (CS-3742); STREAM_BUFFER_OVERFLOW without the "
       "byte for the NUL; CL_RETVAL_PARAMS without info text and for the incomplete CM and CRM",
       {}, {24, 25, 26, 27, 28, 29, 30, 31, 44}, test_wire_sizes},
      {"XML-08", "parse(write(x)) for every control message (CS-3741)",
       "every message comes back from its parser with the fields it was written with, or with today's losses",
       {"write each message as in XML-06, every MIH df and mat and every CRM condition", "parse a fresh copy of "
        "the bytes the receiver reads"},
       "the fields are the written ones, ULONG_MAX and XML special characters included (CS-3742, CS-3743); df cm "
       "and crm are read as undefined, a CM with undefined enums is refused",
       {}, {32, 33, 34, 35, 36, 37}, test_round_trip},
      {"XML-09", "XML escapes (CS-3741)",
       "ocs::comm::XmlText::escape() and ocs::comm::XmlText::unescape() map the special characters as pinned, "
       "\\n and \\r swapped on purpose",
       {"escape and unescape & < > \" ' \\n \\r \\t, a mix and an entity", "unescape stray text"},
       "the escaped forms are the pinned ones and come back; stray & are dropped; nullptr is refused",
       {}, {38, 39}, test_escapes},
      {"XML-10", "df and mat strings (CS-3741)",
       "ocs::comm::mih_data_format_name() and ocs::comm::ack_type_name() name every enum value",
       {"call both for every value and for values out of range"},
       "every value has its pinned string, out of range is \"undefined\"",
       {}, {40, 41}, test_mih_strings},
   });

   cl_com_cleanup_commlib();
   return ret;
}
