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
 * @brief The CCM and the CCRM of the commlib: parsers and writers (CS-3741, moved from cl_xml_parsing.cc and
 *        cl_xml_parsing.h)
 */

#include <cstring>
#include <optional>
#include <string>

#include "comm/lists/cl_errors.h"
#include "comm/ocs_CloseMessage.h"
#include "comm/ocs_XmlText.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log the parsed version of every CCM and CCRM
 *
 * Off by default; useful only when a peer sends XML this parser rejects. The same switch exists in the files of
 * the other messages.
 */
#define CL_DO_XML_DEBUG 0

namespace {

   /** @brief Protocol version this side writes into the CCM */
   constexpr const char *CCM_VERSION = "0.1";
   /** @brief Length of the CCM format string without its parameters, plus the length of `CCM_VERSION`, for sizing
    *         the buffer
    */
   constexpr unsigned long CCM_SIZE = 25;

   /** @brief Protocol version this side writes into the CCRM */
   constexpr const char *CCRM_VERSION = "0.1";
   /** @brief Length of the CCRM format string without its parameters, plus the length of `CCRM_VERSION`, for sizing
    *         the buffer
    */
   constexpr unsigned long CCRM_SIZE = 27;

} // namespace

namespace ocs::comm {

   /**
    * @brief Parse a close request out of a buffer into this message
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults first
    */
   int CloseRequest::parse(unsigned char *buffer, unsigned long buffer_length) {
      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;

      *this = CloseRequest{};

      if (buffer == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      while (buf_pointer < buffer_length) {
         switch (buffer[buf_pointer]) {
            case '=':
               if (in_tag == 1) {
                  if (version_begin == 0 &&
                      XmlScanner::is_version((const char *) buffer, tag_begin, buffer_length)) {
                     version_begin = buf_pointer + 2;
                  }
               }
               break;
            case '<':
               in_tag = 1;
               tag_begin = buf_pointer + 1;
               break;
            case '>':
               in_tag = 0;
               tag_end = buf_pointer - 1;
               if (tag_begin < tag_end && tag_begin > 0) {
                  const char *charptr = (char *) &(buffer[tag_begin]);

                  buffer[buf_pointer] = '\0';

                  if (strcmp(charptr, "/ccm") == 0) {
                     buf_pointer++;
                     continue;
                  }
               }
               break;
         }
         buf_pointer++;
      }

      /* get version */
      if (version_begin > 0 && version_begin < buffer_length) {
         version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
      }

#if CL_DO_XML_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(version)));
#endif
      return CL_RETVAL_OK;
   }

   /**
    * @brief The payload of a close request, `CCM_SIZE` bytes
    * @param[out] written receives the real length of the text; may be nullptr
    * @return the payload, its size is the computed length
    */
   ocs::ByteBuffer CloseRequest::format(int *written) const {
      return XmlText::format_payload(CCM_SIZE, written, "<ccm version=\"%s\"></ccm>", CCM_VERSION);
   }

   /**
    * @brief Parse a close answer out of a buffer into this message
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults first
    */
   int CloseResponse::parse(unsigned char *buffer, unsigned long buffer_length) {
      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;


      *this = CloseResponse{};

      if (buffer == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      while (buf_pointer < buffer_length) {
         switch (buffer[buf_pointer]) {
            case '=':
               if (in_tag == 1) {
                  if (version_begin == 0 &&
                      XmlScanner::is_version((const char *) buffer, tag_begin, buffer_length)) {
                     version_begin = buf_pointer + 2;
                  }
               }
               break;
            case '<':
               in_tag = 1;
               tag_begin = buf_pointer + 1;
               break;
            case '>':
               in_tag = 0;
               tag_end = buf_pointer - 1;
               if (tag_begin < tag_end && tag_begin > 0) {
                  const char *charptr = (char *) &(buffer[tag_begin]);

                  buffer[buf_pointer] = '\0';

                  if (strcmp(charptr, "/ccrm") == 0) {
                     buf_pointer++;
                     continue;
                  }
               }
               break;
         }
         buf_pointer++;
      }


      /* get version */
      if (version_begin > 0 && version_begin < buffer_length) {
         version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
      }

#if CL_DO_XML_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(version)));
#endif

      return CL_RETVAL_OK;
   }

   /**
    * @brief The payload of a close answer, `CCRM_SIZE` bytes
    * @param[out] written receives the real length of the text; may be nullptr
    * @return the payload, its size is the computed length
    */
   ocs::ByteBuffer CloseResponse::format(int *written) const {
      return XmlText::format_payload(CCRM_SIZE, written, "<ccrm version=\"%s\"></ccrm>", CCRM_VERSION);
   }

} // namespace ocs::comm
