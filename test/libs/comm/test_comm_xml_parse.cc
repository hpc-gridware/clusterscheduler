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
 * @brief The fields of the commlib connect messages are parsed exactly (CS-3574)
 *
 * Until CS-3574 cl_xml_parse_CM() and cl_xml_parse_CRM() copied at most 254 characters of a field and left the
 * rest with its closing quote in the buffer, so the following fields were read from the wrong text; the parameters
 * of a connect response were cut at 254 characters; and a closing tag at the start of a connect response gave an
 * end position below 0.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_xml_parsing.h"

static int failed = 0;   ///< the number of failed checks

/**
 * @brief Record the result of one check
 * @param id the check id
 * @param label what the check verifies
 * @param ok the result
 */
static void
ocs_test_check(int id, const char *label, bool ok) {
   printf("%s [T%02d] %s\n", ok ? "ok    " : "FAILED", id, label);
   if (!ok) {
      failed++;
   }
}

/**
 * @brief Format a CM as the commlib writes it and parse it
 * @param dst_host the host of the destination
 * @param rdata_host the host of the client
 * @param rdata_comp the component name of the client
 * @param msg receives the parsed message, the caller frees it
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
   std::vector<char> buffer(static_cast<size_t>(length) + 1, '\0');
   snprintf(buffer.data(), buffer.size(), fmt, CL_CONNECT_MESSAGE_VERSION, CL_CONNECT_MESSAGE_DATA_FORMAT_BIN,
            CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE, dst_host.c_str(), "qmaster", 1L, rdata_host.c_str(),
            rdata_comp.c_str(), 4711L, 6444L, CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED);
   *msg = nullptr;
   return cl_xml_parse_CM(reinterpret_cast<unsigned char *>(buffer.data()), static_cast<unsigned long>(length), msg);
}

/**
 * @brief Parse a CRM given as text
 * @param text the message
 * @param msg receives the parsed message, the caller frees it
 * @return the cl_xml_parse_CRM() return value
 */
static int
ocs_test_crm_parse_text(const std::string &text, cl_com_CRM_t **msg) {
   std::vector<char> buffer(text.begin(), text.end());
   buffer.push_back('\0');
   *msg = nullptr;
   return cl_xml_parse_CRM(reinterpret_cast<unsigned char *>(buffer.data()), static_cast<unsigned long>(text.size()),
                           msg);
}

/**
 * @brief Format a CRM as the commlib writes it and parse it
 * @param rdata_host the host of the service
 * @param params the parameters of the service
 * @param msg receives the parsed message, the caller frees it
 * @return the cl_xml_parse_CRM() return value
 */
static int
ocs_test_crm_parse(const std::string &rdata_host, const std::string &params, cl_com_CRM_t **msg) {
   const char *fmt = CL_CONNECT_RESPONSE_MESSAGE;
   const int length = snprintf(nullptr, 0, fmt, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                               CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, "ok", rdata_host.c_str(), "qmaster",
                               1L, params.c_str());
   std::vector<char> buffer(static_cast<size_t>(length) + 1, '\0');
   snprintf(buffer.data(), buffer.size(), fmt, CL_CONNECT_RESPONSE_MESSAGE_VERSION,
            CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, "ok", rdata_host.c_str(), "qmaster", 1L,
            params.c_str());
   return ocs_test_crm_parse_text(std::string(buffer.data(), static_cast<size_t>(length)), msg);
}

/**
 * @brief A string field of a message, empty for nullptr
 * @param s the field
 * @return the text
 */
static std::string
ocs_test_str(const char *s) {
   return s != nullptr ? s : "";
}

/**
 * @brief The endpoint fields of a CM are read exactly, an over-long one is refused [T01-T04]
 */
static void
test_cm_field_length() {
   cl_com_CM_t *msg = nullptr;

   int ret = ocs_test_cm_parse("dsthost", "clienthost", "qsub", &msg);
   ocs_test_check(1, "a CM is parsed into its endpoint fields",
                  ret == CL_RETVAL_OK && msg != nullptr && msg->dst != nullptr && msg->rdata != nullptr &&
                  ocs_test_str(msg->dst->comp_host) == "dsthost" && ocs_test_str(msg->dst->comp_name) == "qmaster" &&
                  msg->dst->comp_id == 1 && ocs_test_str(msg->rdata->comp_host) == "clienthost" &&
                  ocs_test_str(msg->rdata->comp_name) == "qsub" && msg->rdata->comp_id == 4711);
   cl_com_free_cm_message(&msg);

   const std::string longest_host(255, 'h');
   ret = ocs_test_cm_parse("dsthost", longest_host, "qsub", &msg);
   ocs_test_check(2, "a host name of 255 characters is read in full",
                  ret == CL_RETVAL_OK && msg != nullptr && msg->rdata != nullptr &&
                  ocs_test_str(msg->rdata->comp_host) == longest_host &&
                  ocs_test_str(msg->rdata->comp_name) == "qsub" && msg->rdata->comp_id == 4711);
   cl_com_free_cm_message(&msg);

   ret = ocs_test_cm_parse("dsthost", std::string(300, 'h'), "qsub", &msg);
   ocs_test_check(3, "a CM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);
   cl_com_free_cm_message(&msg);

   ret = ocs_test_cm_parse("dsthost", "clienthost", std::string(300, 'c'), &msg);
   ocs_test_check(4, "a CM with a component name of 300 characters is refused", ret != CL_RETVAL_OK);
   cl_com_free_cm_message(&msg);
}

/**
 * @brief The fields of a CRM are read exactly, an over-long host is refused, the params are kept in full,
 *        a closing tag at the start has no end position below 0 [T05-T07]
 */
static void
test_crm_field_length() {
   cl_com_CRM_t *msg = nullptr;

   std::string params;
   for (int i = 0; i < 40; i++) {
      params += "param_" + std::to_string(i) + "=value:";
   }
   int ret = ocs_test_crm_parse("servicehost", params, &msg);
   ocs_test_check(5, "the params of a CRM longer than 254 characters are read in full",
                  ret == CL_RETVAL_OK && msg != nullptr && ocs_test_str(msg->params) == params &&
                  msg->rdata != nullptr && ocs_test_str(msg->rdata->comp_host) == "servicehost" &&
                  ocs_test_str(msg->rdata->comp_name) == "qmaster" && msg->rdata->comp_id == 1);
   cl_com_free_crm_message(&msg);

   ret = ocs_test_crm_parse(std::string(300, 'h'), "", &msg);
   ocs_test_check(6, "a CRM with a host name of 300 characters is refused", ret != CL_RETVAL_OK);
   cl_com_free_crm_message(&msg);

   // a closing </cs> at the very start and an opening <cs> without a closing one: no cs to read
   ret = ocs_test_crm_parse_text("</cs><cs condition=\"connected\">text", &msg);
   ocs_test_check(7, "a CRM starting with a closing cs tag has no cs text",
                  msg == nullptr || msg->cs_text == nullptr);
   cl_com_free_crm_message(&msg);
}

/**
 * @brief Run the checks
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed
 */
int
main([[maybe_unused]] int argc, [[maybe_unused]] char *argv[]) {
   test_cm_field_length();
   test_crm_field_length();
   if (failed == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: %d check(s) failed\n", failed);
   }
   return failed;
}
