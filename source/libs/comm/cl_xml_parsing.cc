/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The commlib's wire protocol: the control messages and their parsers; the GMSH and the MIH are in
 *        ocs_MessageHeader.cc, the CM and the CRM in ocs_ConnectMessage.cc (CS-3741)
 */

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#include "comm/cl_commlib.h"
#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_util.h"
#include "comm/cl_xml_parsing.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlText.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log every parse step of every message
 *
 * Off by default; useful only when a peer sends XML this parser rejects.
 */
#define CL_DO_XML_DEBUG 0

using ocs::comm::XmlScanner;
using ocs::comm::XmlText;

/** @brief Parse a status answer out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer
 */
int ocs_xml_parse_sirm(unsigned char *buffer, unsigned long buffer_length, cl_com_SIRM_t &message) {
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

   message = cl_com_SIRM_t{};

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
      message.version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

   /* get info */
   if (info_begin > 0 && info_end >= info_begin) {
      buffer[info_end] = '\0';
      std::string info;
      XmlText::unescape((char *) &(buffer[info_begin]), info);
      message.info = std::move(info);
   }

   /* get mid */
   if (mid_begin > 0 && mid_end >= mid_begin) {
      buffer[mid_end] = '\0';
      message.mid = cl_util_get_ulong_value((char *) &(buffer[mid_begin]));
   }

   /* get starttime */
   if (starttime_begin > 0 && starttime_end >= starttime_begin) {
      buffer[starttime_end] = '\0';
      message.starttime = cl_util_get_ulong_value((char *) &(buffer[starttime_begin]));
   }

   /* get runtime */
   if (runtime_begin > 0 && runtime_end >= runtime_begin) {
      buffer[runtime_end] = '\0';
      message.runtime = cl_util_get_ulong_value((char *) &(buffer[runtime_begin]));
   }

   /* get application_messages_brm */
   if (application_messages_brm_begin > 0 && application_messages_brm_end >= application_messages_brm_begin) {
      buffer[application_messages_brm_end] = '\0';
      message.application_messages_brm = cl_util_get_ulong_value(
              (char *) &(buffer[application_messages_brm_begin]));
   }

   /* get application_messages_bwm */
   if (application_messages_bwm_begin > 0 && application_messages_bwm_end >= application_messages_bwm_begin) {
      buffer[application_messages_bwm_end] = '\0';
      message.application_messages_bwm = cl_util_get_ulong_value(
              (char *) &(buffer[application_messages_bwm_begin]));
   }

   /* get application_connections_noc */
   if (application_connections_noc_begin > 0 && application_connections_noc_end >= application_connections_noc_begin) {
      buffer[application_connections_noc_end] = '\0';
      message.application_connections_noc = cl_util_get_ulong_value(
              (char *) &(buffer[application_connections_noc_begin]));
   }

   /* get application_connections_noc */
   if (application_status_begin > 0 && application_status_end >= application_status_begin) {
      buffer[application_status_end] = '\0';
      message.application_status = cl_util_get_ulong_value((char *) &(buffer[application_status_begin]));
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)message.mid);
   DPRINTF_LAYER(COMMD_LAYER, "starttime: %d", (int)message.starttime);
   DPRINTF_LAYER(COMMD_LAYER, "runtime: %d", (int)message.runtime);
   DPRINTF_LAYER(COMMD_LAYER, "brm: %d", (int)message.application_messages_brm);
   DPRINTF_LAYER(COMMD_LAYER, "bwm: %d", (int)message.application_messages_bwm);
   DPRINTF_LAYER(COMMD_LAYER, "noc: %d", (int)message.application_connections_noc);
   DPRINTF_LAYER(COMMD_LAYER, "status: %d", (int)message.application_status);
   DPRINTF_LAYER(COMMD_LAYER, "info: %s", ocs::uti::or_null(XmlScanner::text(message.info)));
#endif

   return CL_RETVAL_OK;
}

/** @brief Parse an acknowledgement out of a buffer
 *
 * The id of the acknowledged message is the text between `<mid>` and `</mid>`. Until CS-3445 the parser cut off
 * its last digit, which went unnoticed because an ACK with an unknown id was given to the last message of the send
 * list.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer
 */
int ocs_xml_parse_am(unsigned char *buffer, unsigned long buffer_length, cl_com_AM_t &message) {
   unsigned long buf_pointer = 0;
   int in_tag = 0;
   unsigned long tag_begin = 0;
   unsigned long tag_end = 0;
   unsigned long version_begin = 0;

   unsigned long mid_begin = 0;
   unsigned long mid_end = 0;
   bool closing_tag;

   message = cl_com_AM_t{};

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
                     // the '<' of "</mid>", where the id ends; "- 2" cut off its last digit (CS-3445)
                     mid_end = tag_begin - 1;
                  }
               }
            }
            break;
      }
      buf_pointer++;
   }


   /* get version */
   if (version_begin > 0 && version_begin < buffer_length) {
      message.version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }


   /* get mid */
   if (mid_begin > 0 && mid_end >= mid_begin) {
      buffer[mid_end] = '\0';
      message.mid = cl_util_get_ulong_value((char *) &(buffer[mid_begin]));
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)message.mid);
#endif

   return CL_RETVAL_OK;

}

/** @brief Parse a close request out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message, which a failed parse may
 *            leave partly filled
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code
 */
int ocs_xml_parse_ccm(unsigned char *buffer, unsigned long buffer_length, cl_com_CCM_t &message) {
   unsigned long buf_pointer = 0;
   int in_tag = 0;
   unsigned long tag_begin = 0;
   unsigned long tag_end = 0;
   unsigned long version_begin = 0;

   message = cl_com_CCM_t{};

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
      message.version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(message.version)));
#endif
   return CL_RETVAL_OK;
}

/** @brief Parse a close answer out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message, which a failed parse may
 *            leave partly filled
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code
 */
int ocs_xml_parse_ccrm(unsigned char *buffer, unsigned long buffer_length, cl_com_CCRM_t &message) {
   unsigned long buf_pointer = 0;
   int in_tag = 0;
   unsigned long tag_begin = 0;
   unsigned long tag_end = 0;
   unsigned long version_begin = 0;


   message = cl_com_CCRM_t{};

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
      message.version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(message.version)));
#endif

   return CL_RETVAL_OK;
}

/** @brief Parse a status request out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer
 */
int ocs_xml_parse_sim(unsigned char *buffer, unsigned long buffer_length, cl_com_SIM_t &message) {
   unsigned long buf_pointer = 0;
   int in_tag = 0;
   unsigned long tag_begin = 0;
   unsigned long tag_end = 0;
   unsigned long version_begin = 0;

   message = cl_com_SIM_t{};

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
      message.version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(message.version)));
#endif
   return CL_RETVAL_OK;
}

/**
 * @brief Format the text of a protocol message into a payload
 *
 * The callers compute the length from the format and its arguments, as the protocol defines it. The payload has
 * exactly that length, whatever vsnprintf() wrote: a longer text is cut, a shorter one leaves the rest of the
 * payload behind its NUL as the allocation left it.
 *
 * @param size the length of the text, without the terminating NUL; more than 0
 * @param[out] written receives what vsnprintf() returned, the real length of the text; may be nullptr
 * @param format the printf() format of the message, e.g. #CL_AM_MESSAGE
 * @param ... its arguments
 * @return the payload of @p size bytes; out of memory terminates the process
 */
[[gnu::format(printf, 3, 4)]] static ocs::ByteBuffer
ocs_xml_format_payload(const unsigned long size, int *written, const char *format, ...) {
   ocs::ByteBuffer payload(size + 1);   // room for the NUL vsnprintf() writes; it is not sent
   va_list args;
   va_start(args, format);
   const int length = vsnprintf(payload.data(), size + 1, format, args);
   va_end(args);
   payload.resize(size);
   if (written != nullptr) {
      *written = length;
   }
   return payload;
}

/**
 * @brief The payload of an acknowledgement (AM)
 *
 * Sized from #CL_AM_MESSAGE_SIZE plus the length of the id.
 *
 * @param mid the id of the acknowledged message
 * @param[out] written receives the real length of the text; may be nullptr
 * @return the payload, its size is the computed length
 */
ocs::ByteBuffer ocs_xml_format_am(const unsigned long mid, int *written) {
   const unsigned long ack_message_size = CL_AM_MESSAGE_SIZE + cl_util_get_ulong_number_length(mid);
   return ocs_xml_format_payload(ack_message_size, written, CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION, mid);
}

/**
 * @brief The payload of a status request (SIM), #CL_SIM_MESSAGE_SIZE bytes
 * @param[out] written receives the real length of the text; may be nullptr
 * @return the payload, its size is the computed length
 */
ocs::ByteBuffer ocs_xml_format_sim(int *written) {
   return ocs_xml_format_payload(CL_SIM_MESSAGE_SIZE, written, CL_SIM_MESSAGE, CL_SIM_MESSAGE_VERSION);
}

/**
 * @brief The payload of a close request (CCM), #CL_CCM_MESSAGE_SIZE bytes
 * @param[out] written receives the real length of the text; may be nullptr
 * @return the payload, its size is the computed length
 */
ocs::ByteBuffer ocs_xml_format_ccm(int *written) {
   return ocs_xml_format_payload(CL_CCM_MESSAGE_SIZE, written, CL_CCM_MESSAGE, CL_CCM_MESSAGE_VERSION);
}

/**
 * @brief The payload of a close answer (CCRM), #CL_CCRM_MESSAGE_SIZE bytes
 * @param[out] written receives the real length of the text; may be nullptr
 * @return the payload, its size is the computed length
 */
ocs::ByteBuffer ocs_xml_format_ccrm(int *written) {
   return ocs_xml_format_payload(CL_CCRM_MESSAGE_SIZE, written, CL_CCRM_MESSAGE, CL_CCRM_MESSAGE_VERSION);
}

/**
 * @brief The payload of a status answer (SIRM)
 *
 * The info text is escaped with XmlText::escape(). Sized from #CL_SIRM_MESSAGE_SIZE plus the lengths of
 * the numbers and of the escaped text.
 *
 * @param mid the id of the SIM being answered
 * @param starttime when this component started
 * @param runtime how long it has been running
 * @param brm messages received but not read by the application
 * @param bwm messages waiting to be sent
 * @param noc number of connections
 * @param status status the application reports
 * @param infotext text the application reports, not yet escaped
 * @param[out] payload receives the payload, its size is the computed length; untouched on an error
 * @param[out] written receives the real length of the text; may be nullptr
 * @return #CL_RETVAL_OK, or the error of XmlText::escape() (#CL_RETVAL_PARAMS for no @p infotext)
 */
int ocs_xml_format_sirm(const unsigned long mid, const unsigned long starttime, const unsigned long runtime,
                        const unsigned long brm, const unsigned long bwm, const unsigned long noc,
                        const unsigned long status, const char *infotext, ocs::ByteBuffer &payload, int *written) {
   std::string xml_infotext;
   const int ret_val = XmlText::escape(infotext, xml_infotext);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   unsigned long sirm_message_size = CL_SIRM_MESSAGE_SIZE; /* already contains sizeof version */
   sirm_message_size += cl_util_get_ulong_number_length(mid);
   sirm_message_size += cl_util_get_ulong_number_length(starttime);
   sirm_message_size += cl_util_get_ulong_number_length(runtime);
   sirm_message_size += cl_util_get_ulong_number_length(brm);
   sirm_message_size += cl_util_get_ulong_number_length(bwm);
   sirm_message_size += cl_util_get_ulong_number_length(noc);
   sirm_message_size += cl_util_get_ulong_number_length(status);
   sirm_message_size += xml_infotext.size();

   payload = ocs_xml_format_payload(sirm_message_size, written, CL_SIRM_MESSAGE,
                                    CL_SIRM_MESSAGE_VERSION,
                                    mid,
                                    starttime,
                                    runtime,
                                    brm,
                                    bwm,
                                    noc,
                                    status,
                                    xml_infotext.c_str());
   return CL_RETVAL_OK;
}
