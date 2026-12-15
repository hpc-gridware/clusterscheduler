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
 * Regression test for CS-2343 (HIGH-COMM-001):
 *   cl_xml_parse_version() wrote charptr[buffer_length - 1] with no bounds
 *   check; the CM/MIH/... parsers could pass version_begin >= buffer_length,
 *   underflowing the length and handing the helper an out-of-bounds pointer
 *   (pre-auth remote crash). The fix clamps version_begin < buffer_length at
 *   the call sites and hardens the helper.
 *
 * The crafted buffer is placed flush against an unmapped guard page so the
 * out-of-bounds access faults deterministically: pre-fix the parser hands an
 * OOB pointer to cl_xml_parse_version() and strchr() reads the guard page
 * (SIGSEGV); post-fix the clamp skips the call and the parser returns cleanly.
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <sys/mman.h>

#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif

#include "comm/cl_commlib.h"
#include "comm/cl_xml_parsing.h"

#include "ocs_module_test.h"

/** @brief Run cl_xml_parse_CM() with @p payload placed flush against a guard
 * page, so any read past the buffer end faults deterministically (CS-2343).
 *
 * @param payload  message body bytes (not NUL-terminated on the wire)
 * @param len      number of bytes in @p payload
 * @param msg_out  out: parsed CM message (caller frees), or nullptr
 * @return the cl_xml_parse_CM() return value
 */
static int parse_cm_at_guard(const char *payload, size_t len, cl_com_CM_t **msg_out) {
   const long ps = sysconf(_SC_PAGESIZE);
   char *region = static_cast<char *>(mmap(nullptr, 2 * ps, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
   *msg_out = nullptr;
   if (region == MAP_FAILED) {
      return CL_RETVAL_MALLOC;
   }
   mprotect(region + ps, ps, PROT_NONE);            // trailing guard page

   char *const buf = region + ps - len;             // last payload byte ends at the boundary
   memcpy(buf, payload, len);

   cl_com_CM_t *msg = nullptr;
   const int ret = cl_xml_parse_CM(reinterpret_cast<unsigned char *>(buf), len, &msg);
   *msg_out = msg;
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
   cl_com_CM_t *msg = nullptr;
   cl_xml_parse_CM(reinterpret_cast<unsigned char *>(ok_buf), strlen(ok_buf), &msg);
   CHECK(1, "COMM-XML: valid version -> parsed as \"9.0\"",
         msg != nullptr && msg->version != nullptr && strcmp(msg->version, "9.0") == 0);
   cl_com_free_cm_message(&msg);
}

/**
 * @brief A version attribute ending at the buffer end is rejected without a crash [T02-T03].
 *
 * A valid <port> (to pass the earlier required-field check) is followed by a
 * tag whose body ends exactly at the '=' of a version attribute, so
 * version_begin reaches buffer_length + 1. Pre-fix this hands an OOB pointer
 * to cl_xml_parse_version() and faults; post-fix the call is skipped and the
 * parser rejects the message cleanly (reaching these CHECKs == no crash).
 *
 * @return nothing; CHECK records the results
 */
static void
test_version_at_buffer_end() {
   printf("\n--- COMM-XML: version= at buffer end (CS-2343) ---\n");
   const char attack[] = "<port>1</port><z version=";
   cl_com_CM_t *msg = nullptr;
   int ret = parse_cm_at_guard(attack, sizeof(attack) - 1, &msg);
   CHECK(2, "COMM-XML: version= at end does not crash, rejected cleanly",
         ret == CL_RETVAL_UNKNOWN);
   CHECK(3, "COMM-XML: degenerate version attribute yields no version",
         msg == nullptr || msg->version == nullptr);
   cl_com_free_cm_message(&msg);
}

/**
 * @brief Parse an acknowledgement as the commlib writes it
 * @param mid the id of the acknowledged message
 * @return the id the parser reads back, or 0 if it parsed nothing
 */
static unsigned long
ocs_test_am_round_trip(const unsigned long mid) {
   char buffer[128];
   const int length = snprintf(buffer, sizeof(buffer), CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION, mid);
   cl_com_AM_t *am = nullptr;
   const int ret = cl_xml_parse_AM(reinterpret_cast<unsigned char *>(buffer), static_cast<unsigned long>(length), &am);
   const unsigned long parsed = ret == CL_RETVAL_OK && am != nullptr ? am->mid : 0;
   cl_com_free_am_message(&am);
   return parsed;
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

/** @brief Run cl_xml_parse_CRM() with @p payload placed flush against a guard page
 * @param payload  message body bytes (not NUL-terminated on the wire)
 * @param len      number of bytes in @p payload
 * @param msg_out  out: parsed CRM message (caller frees), or nullptr
 * @return the cl_xml_parse_CRM() return value
 */
static int parse_crm_at_guard(const char *payload, size_t len, cl_com_CRM_t **msg_out) {
   const long ps = sysconf(_SC_PAGESIZE);
   char *region = static_cast<char *>(mmap(nullptr, 2 * ps, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
   *msg_out = nullptr;
   if (region == MAP_FAILED) {
      return CL_RETVAL_MALLOC;
   }
   mprotect(region + ps, ps, PROT_NONE);            // trailing guard page

   char *const buf = region + ps - len;             // last payload byte ends at the boundary
   memcpy(buf, payload, len);

   cl_com_CRM_t *msg = nullptr;
   const int ret = cl_xml_parse_CRM(reinterpret_cast<unsigned char *>(buf), len, &msg);
   *msg_out = msg;
   munmap(region, 2 * ps);
   return ret;
}

/**
 * @brief Format a CM as the commlib writes it and parse it
 * @param dst_host the host of the destination
 * @param rdata_host the host of the client
 * @param rdata_comp the component name of the client
 * @param[out] msg the parsed message (caller frees), nullptr if the parse failed
 * @return the cl_xml_parse_CM() return value
 */
static int
ocs_test_cm_parse(const std::string &dst_host, const std::string &rdata_host, const std::string &rdata_comp,
                  cl_com_CM_t **msg) {
   const char *fmt = CL_CONNECT_MESSAGE;
   const int length = snprintf(nullptr, 0, fmt, CL_CONNECT_MESSAGE_VERSION, CL_CONNECT_MESSAGE_DATA_FORMAT_BIN,
                               CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE, dst_host.c_str(), "qmaster", 1L,
                               rdata_host.c_str(), rdata_comp.c_str(), 4711L, 6444L,
                               CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED);
   std::string buffer(static_cast<std::size_t>(length) + 1, '\0');
   snprintf(buffer.data(), buffer.size(), fmt, CL_CONNECT_MESSAGE_VERSION, CL_CONNECT_MESSAGE_DATA_FORMAT_BIN,
            CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE, dst_host.c_str(), "qmaster", 1L, rdata_host.c_str(),
            rdata_comp.c_str(), 4711L, 6444L, CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED);
   cl_com_free_cm_message(msg);
   const int ret = cl_xml_parse_CM(reinterpret_cast<unsigned char *>(buffer.data()),
                                   static_cast<unsigned long>(length), msg);
   if (ret != CL_RETVAL_OK) {
      cl_com_free_cm_message(msg);
   }
   return ret;
}

/**
 * @brief Format a CRM as the commlib writes it and parse it
 * @param rdata_host the host of the service
 * @param params the parameters of the service
 * @param[out] msg the parsed message (caller frees), nullptr if the parse failed
 * @return the cl_xml_parse_CRM() return value
 */
static int
ocs_test_crm_parse(const std::string &rdata_host, const std::string &params, cl_com_CRM_t **msg) {
   const char *fmt = CL_CONNECT_RESPONSE_MESSAGE;
   const int length = snprintf(nullptr, 0, fmt, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                               CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, "ok", rdata_host.c_str(), "qmaster",
                               1L, params.c_str());
   std::string buffer(static_cast<std::size_t>(length) + 1, '\0');
   snprintf(buffer.data(), buffer.size(), fmt, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
            CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, "ok", rdata_host.c_str(), "qmaster", 1L,
            params.c_str());
   cl_com_free_crm_message(msg);
   const int ret = cl_xml_parse_CRM(reinterpret_cast<unsigned char *>(buffer.data()),
                                    static_cast<unsigned long>(length), msg);
   if (ret != CL_RETVAL_OK) {
      cl_com_free_crm_message(msg);
   }
   return ret;
}

/**
 * @brief Compare a parsed C string with the expected text
 * @param value the parsed string, may be nullptr
 * @param expected the expected text
 * @return true if @p value is set and equals @p expected
 */
static bool
ocs_test_equals(const char *value, const std::string &expected) {
   return value != nullptr && expected == value;
}

/**
 * @brief The endpoint fields of a CM are read exactly, an over-long one is refused [T08-T11]
 *
 * Until CS-3574 the parser copied at most 254 characters of a field and left the rest with its closing quote in the
 * buffer; the next field then started at that quote, so comp_name and comp_id were read from the wrong text.
 *
 * @return nothing; CHECK records the results
 */
static void
test_cm_field_length() {
   printf("\n--- COMM-XML: endpoint fields of a CM (CS-3574) ---\n");
   cl_com_CM_t *msg = nullptr;

   int ret = ocs_test_cm_parse("dsthost", "clienthost", "qsub", &msg);
   CHECK(8, "COMM-XML: a CM is parsed into its endpoint fields",
         ret == CL_RETVAL_OK && msg != nullptr && msg->dst != nullptr && msg->rdata != nullptr &&
         ocs_test_equals(msg->dst->comp_host, "dsthost") && ocs_test_equals(msg->dst->comp_name, "qmaster") &&
         msg->dst->comp_id == 1 && ocs_test_equals(msg->rdata->comp_host, "clienthost") &&
         ocs_test_equals(msg->rdata->comp_name, "qsub") && msg->rdata->comp_id == 4711);

   const std::string longest_host(256, 'h');
   ret = ocs_test_cm_parse("dsthost", longest_host, "qsub", &msg);
   CHECK(9, "COMM-XML: a host name of 256 characters is read in full",
         ret == CL_RETVAL_OK && msg != nullptr && msg->rdata != nullptr &&
         ocs_test_equals(msg->rdata->comp_host, longest_host) && ocs_test_equals(msg->rdata->comp_name, "qsub") &&
         msg->rdata->comp_id == 4711);

   const std::string long_host(300, 'h');
   ret = ocs_test_cm_parse("dsthost", long_host, "qsub", &msg);
   CHECK(10, "COMM-XML: a CM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);

   const std::string long_comp(300, 'c');
   ret = ocs_test_cm_parse("dsthost", "clienthost", long_comp, &msg);
   CHECK(11, "COMM-XML: a CM with a component name of 300 characters is refused", ret != CL_RETVAL_OK);
   cl_com_free_cm_message(&msg);
}

/**
 * @brief The fields of a CRM are read exactly, an over-long host is refused, the params are kept in full [T12-T14]
 *
 * Until CS-3574 the parameters were cut at 254 characters, an over-long host shifted the following fields, and a
 * closing tag at the start of the buffer made the end of a field wrap around.
 *
 * @return nothing; CHECK records the results
 */
static void
test_crm_field_length() {
   printf("\n--- COMM-XML: fields of a CRM (CS-3574) ---\n");
   cl_com_CRM_t *msg = nullptr;

   std::string params;
   for (int i = 0; i < 40; i++) {
      params += "param_" + std::to_string(i) + "=value:";
   }
   int ret = ocs_test_crm_parse("servicehost", params, &msg);
   CHECK(12, "COMM-XML: the params of a CRM longer than 254 characters are read in full",
         ret == CL_RETVAL_OK && msg != nullptr && ocs_test_equals(msg->params, params) && msg->rdata != nullptr &&
         ocs_test_equals(msg->rdata->comp_host, "servicehost") && ocs_test_equals(msg->rdata->comp_name, "qmaster") &&
         msg->rdata->comp_id == 1);

   const std::string long_host(300, 'h');
   ret = ocs_test_crm_parse(long_host, "", &msg);
   CHECK(13, "COMM-XML: a CRM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);
   cl_com_free_crm_message(&msg);

   // a closing tag at the start of the buffer made the end of the field wrap around; the parser then read past the
   // buffer end - here into the guard page
   const char closing_first[] = "</params><params>gdi_timeout=60";
   ret = parse_crm_at_guard(closing_first, sizeof(closing_first) - 1, &msg);
   CHECK(14, "COMM-XML: a CRM starting with a closing tag is parsed without reading past the buffer",
         msg == nullptr || msg->params == nullptr || strlen(msg->params) < sizeof(closing_first));
   cl_com_free_crm_message(&msg);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr);

   int ret = ocs::module_test::run(argc, argv, {
      {"XML-01", "version attribute of a commlib message",
       "cl_xml_parse_CM() extracts a well-formed version attribute unchanged",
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
       "cl_xml_parse_AM() reads back the id of the acknowledged message with all its digits",
       {"format AMs for the ids 1, 47, 4711 and 4294967295 as the commlib sends them", "parse them"},
       "every parsed id equals the id that was formatted",
       {}, {4, 5, 6, 7}, test_am_mid},
      {"XML-04", "endpoint fields of a connect message (CS-3574)",
       "cl_xml_parse_CM() reads host, component name and id of both endpoints exactly and refuses a field longer "
       "than a host name may be",
       {"format CMs as the commlib sends them: short names, a host of 256 characters, a host and a component name "
        "of 300 characters", "parse them"},
       "the short and the longest host are read exactly, the CMs with a 300 character field are refused",
       {}, {8, 9, 10, 11}, test_cm_field_length},
      {"XML-05", "fields of a connect response (CS-3574)",
       "cl_xml_parse_CRM() keeps parameters of any length and refuses a host longer than a host name may be",
       {"format a CRM with parameters of more than 254 characters", "format a CRM with a host of 300 characters",
        "parse them", "parse a CRM starting with </params> flush against an unmapped guard page"},
       "the parameters and the endpoint come back exactly, the CRM with the long host is refused, a CRM starting "
       "with a closing tag is parsed without reading past its end",
       {}, {12, 13, 14}, test_crm_field_length},
   });

   cl_com_cleanup_commlib();
   return ret;
}
