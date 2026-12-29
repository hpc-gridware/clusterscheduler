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
 * @brief The status messages of the commlib: parsers and writers of the SIM and the SIRM (CS-3741)
 */

#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_util.h"
#include "comm/ocs_StatusMessage.h"
#include "comm/ocs_XmlText.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log every parsed field of every status message
 *
 * Off by default; useful only when a peer sends XML this parser rejects. The same switch exists in the files of
 * the other messages.
 */
#define CL_DO_XML_DEBUG 0

namespace {

   /** @brief Protocol version this side writes into the SIM */
   constexpr const char *SIM_VERSION = "0.1";
   /** @brief Length of the SIM format string without its parameters, plus the length of `SIM_VERSION`, for sizing
    *         the buffer
    */
   constexpr unsigned long SIM_SIZE = 25;

   /** @brief Protocol version this side writes into the SIRM */
   constexpr const char *SIRM_VERSION = "0.1";
   /** @brief Length of the SIRM format string without its parameters, plus the length of `SIRM_VERSION`, for
    *         sizing the buffer
    */
   constexpr unsigned long SIRM_SIZE = 218;

} // namespace

namespace ocs::comm {

   /**
    * @brief Parse a status request out of a buffer into this message
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults first
    */
   int StatusInfoRequest::parse(unsigned char *buffer, unsigned long buffer_length) {
      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;

      *this = StatusInfoRequest{};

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

                  if (strcmp(charptr, "/sim") == 0) {
                     buf_pointer++;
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
    * @brief The payload of a status request, `SIM_SIZE` bytes
    * @param[out] written receives the real length of the text; may be nullptr
    * @return the payload, its size is the computed length
    */
   ocs::ByteBuffer StatusInfoRequest::format(int *written) const {
      return XmlText::format_payload(SIM_SIZE, written, "<sim version=\"%s\"></sim>", SIM_VERSION);
   }

   /**
    * @brief Parse a status answer out of a buffer into this message
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults first
    */
   int StatusInfo::parse(unsigned char *buffer, unsigned long buffer_length) {
      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;

      unsigned long mid_begin = 0;
      unsigned long mid_end = 0;

      unsigned long starttime_begin = 0;
      unsigned long starttime_end = 0;

      unsigned long runtime_begin = 0;
      unsigned long runtime_end = 0;

      unsigned long application_messages_brm_begin = 0;
      unsigned long application_messages_brm_end = 0;

      unsigned long application_messages_bwm_begin = 0;
      unsigned long application_messages_bwm_end = 0;

      unsigned long application_connections_noc_begin = 0;
      unsigned long application_connections_noc_end = 0;

      unsigned long application_status_begin = 0;
      unsigned long application_status_end = 0;

      unsigned long info_begin = 0;
      unsigned long info_end = 0;
      bool closing_tag;

      *this = StatusInfo{};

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

                  if (charptr[0] == '/') {
                     closing_tag = true;
                     charptr++;
                  } else {
                     closing_tag = false;
                  }

                  buffer[buf_pointer] = '\0';

                  if (strcmp(charptr, "mid") == 0) {
                     if (!closing_tag) {
                        mid_begin = tag_end + 2;
                     } else {
                        mid_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "starttime") == 0) {
                     if (!closing_tag) {
                        starttime_begin = tag_end + 2;
                     } else {
                        starttime_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "runtime") == 0) {
                     if (!closing_tag) {
                        runtime_begin = tag_end + 2;
                     } else {
                        runtime_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "brm") == 0) {
                     if (!closing_tag) {
                        application_messages_brm_begin = tag_end + 2;
                     } else {
                        application_messages_brm_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "bwm") == 0) {
                     if (!closing_tag) {
                        application_messages_bwm_begin = tag_end + 2;
                     } else {
                        application_messages_bwm_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "noc") == 0) {
                     if (!closing_tag) {
                        application_connections_noc_begin = tag_end + 2;
                     } else {
                        application_connections_noc_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "status") == 0) {
                     if (!closing_tag) {
                        application_status_begin = tag_end + 2;
                     } else {
                        application_status_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "info") == 0) {
                     if (!closing_tag) {
                        info_begin = tag_end + 2;
                     } else {
                        info_end = tag_begin - 1;
                     }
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

      /* get info */
      if (info_begin > 0 && info_end >= info_begin) {
         buffer[info_end] = '\0';
         std::string unescaped;
         XmlText::unescape((char *) &(buffer[info_begin]), unescaped);
         info = std::move(unescaped);
      }

      /* get mid */
      if (mid_begin > 0 && mid_end >= mid_begin) {
         buffer[mid_end] = '\0';
         mid = cl_util_get_ulong_value((char *) &(buffer[mid_begin]));
      }

      /* get starttime */
      if (starttime_begin > 0 && starttime_end >= starttime_begin) {
         buffer[starttime_end] = '\0';
         starttime = cl_util_get_ulong_value((char *) &(buffer[starttime_begin]));
      }

      /* get runtime */
      if (runtime_begin > 0 && runtime_end >= runtime_begin) {
         buffer[runtime_end] = '\0';
         runtime = cl_util_get_ulong_value((char *) &(buffer[runtime_begin]));
      }

      /* get application_messages_brm */
      if (application_messages_brm_begin > 0 && application_messages_brm_end >= application_messages_brm_begin) {
         buffer[application_messages_brm_end] = '\0';
         application_messages_brm = cl_util_get_ulong_value((char *) &(buffer[application_messages_brm_begin]));
      }

      /* get application_messages_bwm */
      if (application_messages_bwm_begin > 0 && application_messages_bwm_end >= application_messages_bwm_begin) {
         buffer[application_messages_bwm_end] = '\0';
         application_messages_bwm = cl_util_get_ulong_value((char *) &(buffer[application_messages_bwm_begin]));
      }

      /* get application_connections_noc */
      if (application_connections_noc_begin > 0 &&
          application_connections_noc_end >= application_connections_noc_begin) {
         buffer[application_connections_noc_end] = '\0';
         application_connections_noc =
            cl_util_get_ulong_value((char *) &(buffer[application_connections_noc_begin]));
      }

      /* get application_status */
      if (application_status_begin > 0 && application_status_end >= application_status_begin) {
         buffer[application_status_end] = '\0';
         application_status = cl_util_get_ulong_value((char *) &(buffer[application_status_begin]));
      }

#if CL_DO_XML_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(version)));
      DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)mid);
      DPRINTF_LAYER(COMMD_LAYER, "starttime: %d", (int)starttime);
      DPRINTF_LAYER(COMMD_LAYER, "runtime: %d", (int)runtime);
      DPRINTF_LAYER(COMMD_LAYER, "brm: %d", (int)application_messages_brm);
      DPRINTF_LAYER(COMMD_LAYER, "bwm: %d", (int)application_messages_bwm);
      DPRINTF_LAYER(COMMD_LAYER, "noc: %d", (int)application_connections_noc);
      DPRINTF_LAYER(COMMD_LAYER, "status: %d", (int)application_status);
      DPRINTF_LAYER(COMMD_LAYER, "info: %s", ocs::uti::or_null(XmlScanner::text(info)));
#endif

      return CL_RETVAL_OK;
   }

   /**
    * @brief The payload of this status answer
    *
    * `info` is escaped with XmlText::escape(). Sized from `SIRM_SIZE` plus the lengths of the numbers and of the
    * escaped text.
    *
    * @param[out] payload receives the payload, its size is the computed length; untouched on an error
    * @param[out] written receives the real length of the text; may be nullptr
    * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS if `info` is not set
    */
   int StatusInfo::format(ocs::ByteBuffer &payload, int *written) const {
      if (!info) {
         return CL_RETVAL_PARAMS;
      }
      std::string xml_infotext;
      const int ret_val = XmlText::escape(info->c_str(), xml_infotext);
      if (ret_val != CL_RETVAL_OK) {
         return ret_val;
      }

      unsigned long sirm_message_size = SIRM_SIZE; /* already contains sizeof version */
      sirm_message_size += cl_util_get_ulong_number_length(mid);
      sirm_message_size += cl_util_get_ulong_number_length(starttime);
      sirm_message_size += cl_util_get_ulong_number_length(runtime);
      sirm_message_size += cl_util_get_ulong_number_length(application_messages_brm);
      sirm_message_size += cl_util_get_ulong_number_length(application_messages_bwm);
      sirm_message_size += cl_util_get_ulong_number_length(application_connections_noc);
      sirm_message_size += cl_util_get_ulong_number_length(application_status);
      sirm_message_size += xml_infotext.size();

      payload = XmlText::format_payload(sirm_message_size, written,
                                        "<sirm version=\"%s\"><mid>%lu</mid><starttime>%lu</starttime>"
                                        "<runtime>%lu</runtime><application><messages><brm>%lu</brm>"
                                        "<bwm>%lu</bwm></messages><connections><noc>%lu</noc></connections>"
                                        "<status>%lu</status></application><info>%s</info></sirm>",
                                        SIRM_VERSION,
                                        mid,
                                        starttime,
                                        runtime,
                                        application_messages_brm,
                                        application_messages_bwm,
                                        application_connections_noc,
                                        application_status,
                                        xml_infotext.c_str());
      return CL_RETVAL_OK;
   }

} // namespace ocs::comm
