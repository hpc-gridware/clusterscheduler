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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The CM and the CRM of the commlib: parsers, writers and the strings of their values (CS-3741)
 */

#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlText.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log every parsed field of every CRM
 *
 * Off by default; useful only when a peer sends XML this parser rejects. The same switch exists in
 * the files of the other messages.
 */
#define CL_DO_XML_DEBUG 0

namespace {

   /** @brief Protocol version this side writes into the CM */
   constexpr const char *CM_VERSION = "0.4";

   constexpr const char *CM_DATA_FORMAT_BIN = "bin";       ///< The client asks for binary payload
   constexpr const char *CM_DATA_FORMAT_XML = "xml";       ///< The client asks for XML payload
   constexpr const char *CM_DATA_FLOW_STREAM = "stream";   ///< The client asks for a stream oriented connection
   constexpr const char *CM_DATA_FLOW_MESSAGE = "message"; ///< The client asks for a message oriented connection
   /// The client allows the service to close this connection to make room
   constexpr const char *CM_AUTOCLOSE_ENABLED = "enabled";
   constexpr const char *CM_AUTOCLOSE_DISABLED = "disabled"; ///< The client does not allow that

   /** @brief Protocol version this side writes into the CRM */
   constexpr const char *CRM_VERSION = "0.3";

   /** @brief A CRM condition: the value and the string it is sent as */
   struct ConnectionStatusName {
      cl_xml_connection_status_t status; ///< The value
      const char *name;                  ///< The string in the `condition` attribute
   };

   /** @brief Every condition a CRM can carry; the only place where values and strings are paired, read in both
    *         directions. #CL_CRM_CS_UNDEFINED has no string.
    */
   constexpr std::array<ConnectionStatusName, 5> CRM_CONNECTION_STATUS_NAMES{{
      {CL_CRM_CS_CONNECTED, "connected"},                 // the service admits the client
      {CL_CRM_CS_DENIED, "access denied"},                // refused, see CL_CRM_CS_DENIED
      {CL_CRM_CS_ENDPOINT_NOT_UNIQUE, "endpoint not unique"}, // a component of that name and id is connected
      {CL_CRM_CS_UNSUPPORTED, "unsupported data format"}, // the service does not speak the data format asked for
      {CL_CRM_CS_NOT_READY, "service not ready"},         // refused for now, see CL_CRM_CS_NOT_READY
   }};

   /**
    * @brief The string a CRM condition is sent as
    * @param status the condition
    * @return the string, e.g. `"connected"`; nullptr for #CL_CRM_CS_UNDEFINED and for a value out of range
    */
   const char *
   connection_status_name(const cl_xml_connection_status_t status) {
      for (const ConnectionStatusName &entry : CRM_CONNECTION_STATUS_NAMES) {
         if (entry.status == status) {
            return entry.name;
         }
      }
      return nullptr;
   }

   /**
    * @brief The CRM condition a string stands for
    * @param name the string of the `condition` attribute
    * @return the condition, #CL_CRM_CS_UNDEFINED for an unknown string
    */
   cl_xml_connection_status_t
   connection_status_of(const std::string &name) {
      for (const ConnectionStatusName &entry : CRM_CONNECTION_STATUS_NAMES) {
         if (name == entry.name) {
            return entry.status;
         }
      }
      return CL_CRM_CS_UNDEFINED;
   }

   /**
    * @brief The text of a range of the message, up to the first NUL in it
    *
    * @param buffer the message
    * @param begin the first position of the text
    * @param end the last position of the text, not before @p begin
    * @return the text
    */
   std::string
   text_until_nul(const unsigned char *const buffer, const unsigned long begin, const unsigned long end) {
      const char *const text = reinterpret_cast<const char *>(&buffer[begin]);
      return {text, strnlen(text, end - begin + 1)};
   }

} // namespace

namespace ocs::comm {

   /**
    * @brief Parse a client's connect message out of a buffer into this message
    *
    * Host and component names of `dst` and `rdata` are unescaped (CS-3743).
    *
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code; the message is
    *         reset to its defaults first, a failed parse may leave it partly filled
    */
   int ConnectMessage::parse(unsigned char *buffer, unsigned long buffer_length) {

      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;
      unsigned long df_begin = 0;
      unsigned long df_end = 0;
      unsigned long ct_begin = 0;
      unsigned long ct_end = 0;
      unsigned long dst_begin = 0;
      unsigned long dst_end = 0;
      unsigned long rdata_begin = 0;
      unsigned long rdata_end = 0;
      unsigned long port_begin = 0;
      unsigned long port_end = 0;
      unsigned long autoclose_begin = 0;
      unsigned long autoclose_end = 0;
      bool closing_tag;

      *this = ConnectMessage{};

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

                  if (strncmp(charptr, "df", 2) == 0) {
                     if (!closing_tag) {
                        df_begin = buf_pointer + 1;
                     } else {
                        df_end = buf_pointer - 4;
                     }
                  } else if (strncmp(charptr, "ct", 2) == 0) {
                     if (!closing_tag) {
                        ct_begin = buf_pointer + 1;
                     } else {
                        ct_end = buf_pointer - 4;
                     }
                  } else if (strncmp(charptr, "port", 4) == 0) {
                     if (!closing_tag) {
                        port_begin = buf_pointer + 1;
                     } else {
                        port_end = buf_pointer - 6;
                     }
                  } else if (strncmp(charptr, "ac", 2) == 0) {
                     if (!closing_tag) {
                        autoclose_begin = buf_pointer + 1;
                     } else {
                        autoclose_end = buf_pointer - 4;
                     }
                  } else if (strncmp(charptr, "rdata", 5) == 0) {
                     if (!closing_tag) {
                        if (rdata_begin == 0) {
                           rdata_begin = tag_begin;
                        }
                     } else {
                        rdata_end = buf_pointer - 7;
                     }
                  } else if (strncmp(charptr, "dst", 3) == 0) {
                     if (!closing_tag) {
                        if (dst_begin == 0) {
                           dst_begin = tag_begin;
                        }
                     } else {
                        dst_end = buf_pointer - 5;
                     }
                  }
               }
               break;
         }
         buf_pointer++;
      }

      if (df_begin > 0 && df_end >= df_begin) {
         char *charptr = (char *) &(buffer[df_begin]);
         buffer[df_end] = '\0';
         if (strcmp(CM_DATA_FORMAT_BIN, charptr) == 0) {
            df = CL_CM_DF_BIN;
         } else if (strcmp(CM_DATA_FORMAT_XML, charptr) == 0) {
            df = CL_CM_DF_XML;
         }
      }

      if (ct_begin > 0 && ct_end >= ct_begin) {
         char *charptr = (char *) &(buffer[ct_begin]);
         buffer[ct_end] = '\0';
         if (strcmp(CM_DATA_FLOW_STREAM, charptr) == 0) {
            ct = CL_CM_CT_STREAM;
         } else if (strcmp(CM_DATA_FLOW_MESSAGE, charptr) == 0) {
            ct = CL_CM_CT_MESSAGE;
         }
      }

      if (port_begin > 0 && port_end >= port_begin) {
         char *charptr = (char *) &(buffer[port_begin]);
         buffer[port_end] = '\0';
         port = ocs::uti::parse_ulong_prefix(charptr);
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "port information undefined");
         return CL_RETVAL_UNKNOWN;
      }

      if (autoclose_begin > 0 && autoclose_end >= autoclose_begin) {
         char *charptr = (char *) &(buffer[autoclose_begin]);
         buffer[autoclose_end] = '\0';
         if (strcmp(CM_AUTOCLOSE_ENABLED, charptr) == 0) {
            ac = CL_CM_AC_ENABLED;
         } else if (strcmp(CM_AUTOCLOSE_DISABLED, charptr) == 0) {
            ac = CL_CM_AC_DISABLED;
         }
      }

      /* get version */
      if (version_begin > 0 && version_begin < buffer_length) {
         version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
         if (!version) {
            DPRINTF_LAYER(COMMD_LAYER, "version information undefined");
            return CL_RETVAL_UNKNOWN;
         }
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "no version information found");
         return CL_RETVAL_UNKNOWN;
      }

      if (df == CL_CM_DF_UNDEFINED) {
         DPRINTF_LAYER(COMMD_LAYER, "data format undefined");
         return CL_RETVAL_UNKNOWN;
      }

      if (ct == CL_CM_CT_UNDEFINED) {
         DPRINTF_LAYER(COMMD_LAYER, "connection type undefined");
         return CL_RETVAL_UNKNOWN;
      }

      if (ac == CL_CM_AC_UNDEFINED) {
         DPRINTF_LAYER(COMMD_LAYER, "autoclose option undefined");
         return CL_RETVAL_UNKNOWN;
      }

      /* get rdata */
      if (rdata_begin > 0 && rdata_end >= rdata_begin) {
         rdata.emplace();
         if (!XmlScanner::endpoint(buffer, rdata_begin, rdata_end, *rdata)) {
            DPRINTF_LAYER(COMMD_LAYER, "rdata value too long");
            return CL_RETVAL_UNKNOWN;
         }
      }

      /* get dst data */
      if (dst_begin > 0 && dst_end >= dst_begin) {
         dst.emplace();
         if (!XmlScanner::endpoint(buffer, dst_begin, dst_end, *dst)) {
            DPRINTF_LAYER(COMMD_LAYER, "dst value too long");
            return CL_RETVAL_UNKNOWN;
         }
      }

      /* check complete return structure of dst and rdata */
      // the names of a parsed endpoint are always set, an absent one is the empty string
      if (!dst) {
         DPRINTF_LAYER(COMMD_LAYER, "dst information not set");
         return CL_RETVAL_UNKNOWN;
      }
      if (!rdata) {
         DPRINTF_LAYER(COMMD_LAYER, "rdata information not set");
         return CL_RETVAL_UNKNOWN;
      }
      return CL_RETVAL_OK;
   }

   namespace {

      /**
       * @brief Write a GMSH and the formatted message it announces into a buffer
       *
       * The GMSH is sized by formatting it with the length of @p message. Both are copied only if they fit with a
       * terminating NUL behind the message, which is not sent.
       *
       * @param message the formatted message
       * @param message_length what XmlText::format_payload() reported for it, -1 if it could not be formatted
       * @param buffer the write buffer of the connection
       * @param buffer_size its size
       * @param[out] result receives the sizes, also on an overflow, and the snprintf() results; reset by the caller
       * @return #CL_RETVAL_OK, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if GMSH and message do not fit with a terminating
       *         NUL, #CL_RETVAL_UNKNOWN if either could not be formatted; nothing is written then
       */
      int write_with_gmsh(const ocs::ByteBuffer &message, const int message_length, unsigned char *buffer,
                          const unsigned long buffer_size, FormatResult &result) {
         if (message_length < 0) {
            return CL_RETVAL_UNKNOWN;
         }
         const int gmsh_length = GeneralHeader::format(nullptr, 0, message.size());
         if (gmsh_length < 0) {
            return CL_RETVAL_UNKNOWN;
         }
         result.gmsh_size = static_cast<unsigned long>(gmsh_length);
         result.message_size = message.size();

         if (buffer_size < (result.gmsh_size + result.message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         result.gmsh_written = GeneralHeader::format(buffer, buffer_size, result.message_size);
         memcpy(&buffer[result.gmsh_size], message.data(), result.message_size);
         buffer[result.gmsh_size + result.message_size] = '\0';
         result.message_written = message_length;
         return CL_RETVAL_OK;
      }

   } // namespace

   /**
    * @brief Write the GMSH and this CM into a buffer
    *
    * The CM is formatted first and sized from what was formatted, the GMSH announcing that size likewise. Host and
    * component names are escaped with XmlText::escape() (CS-3743). An undefined data format, connection type or
    * autoclose value is written as the empty string. Before CS-3741 the endpoints were references that could not be
    * missing; an unset one is refused now.
    *
    * @param buffer the write buffer of the connection
    * @param buffer_size its size
    * @param[out] result receives the formatted sizes, also on an overflow, and the snprintf() results
    * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS if `dst` or `rdata` is not set, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if
    *         GMSH and CM do not fit with a terminating NUL, #CL_RETVAL_UNKNOWN if either could not be formatted;
    *         nothing is written then
    */
   int ConnectMessage::format(unsigned char *buffer, const unsigned long buffer_size, FormatResult &result) const {
      const char *format_type = "";
      const char *flow_type = "";
      const char *autoclose = "";

      result = FormatResult{};

      if (!dst || !rdata) {
         return CL_RETVAL_PARAMS;
      }

      std::string dst_host;
      std::string dst_comp;
      std::string rdata_host;
      std::string rdata_comp;
      int ret_val = XmlText::escape_endpoint(*dst, dst_host, dst_comp);
      if (ret_val == CL_RETVAL_OK) {
         ret_val = XmlText::escape_endpoint(*rdata, rdata_host, rdata_comp);
      }
      if (ret_val != CL_RETVAL_OK) {
         return ret_val;
      }

      if (df == CL_CM_DF_BIN) {
         format_type = CM_DATA_FORMAT_BIN;
      } else if (df == CL_CM_DF_XML) {
         format_type = CM_DATA_FORMAT_XML;
      }

      if (ct == CL_CM_CT_STREAM) {
         flow_type = CM_DATA_FLOW_STREAM;
      } else if (ct == CL_CM_CT_MESSAGE) {
         flow_type = CM_DATA_FLOW_MESSAGE;
      }

      if (ac == CL_CM_AC_ENABLED) {
         autoclose = CM_AUTOCLOSE_ENABLED;
      } else if (ac == CL_CM_AC_DISABLED) {
         autoclose = CM_AUTOCLOSE_DISABLED;
      }

      // the format is a literal in the call, so that -Wformat checks the arguments
      int message_length = -1;
      const ocs::ByteBuffer message = XmlText::format_payload(&message_length,
                                                              "<cm version=\"%s\"><df>%s</df><ct>%s</ct>"
                                                              "<dst host=\"%s\" comp=\"%s\" id=\"%lu\"></dst>"
                                                              "<rdata host=\"%s\" comp=\"%s\" id=\"%lu\"></rdata>"
                                                              "<port>%lu</port><ac>%s</ac></cm>",
                                                              CM_VERSION,
                                                              format_type,
                                                              flow_type,
                                                              dst_host.c_str(),
                                                              dst_comp.c_str(),
                                                              dst->comp_id,
                                                              rdata_host.c_str(),
                                                              rdata_comp.c_str(),
                                                              rdata->comp_id,
                                                              port,
                                                              autoclose);
      return write_with_gmsh(message, message_length, buffer, buffer_size, result);
   }

   /**
    * @brief Parse a service's connect answer out of a buffer into this message
    *
    * The status text, the host and component name of `rdata` and the parameters are unescaped (CS-3743); the
    * parameters are left as one `name=value:name=value` string for ocs::comm::Connection::complete_request() to
    * split.
    * The condition is mapped through the same table the writer uses; an unknown one leaves #CL_CRM_CS_UNDEFINED.
    *
    * @param buffer the received bytes, changed by the parser
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code; the message is
    *         reset to its defaults first, a failed parse may leave it partly filled
    */
   int ConnectResponse::parse(unsigned char *buffer, unsigned long buffer_length) {

      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;
      unsigned long cs_begin = 0;
      unsigned long cs_end = 0;

      unsigned long rdata_begin = 0;
      unsigned long rdata_end = 0;
      bool closing_tag;

      unsigned long params_begin = 0;
      unsigned long params_end = 0;

      *this = ConnectResponse{};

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

                  /* set string end to ">" position of tag */
                  buffer[buf_pointer] = '\0';

                  if (strncmp(charptr, "cs", 2) == 0) {
                     if (!closing_tag) {
                        if (cs_begin == 0) {
                           cs_begin = tag_begin + 3;
                        }
                     } else if (buf_pointer >= 5) {
                        // a closing tag at the start of the buffer has no text before it (CS-3574)
                        cs_end = buf_pointer - 5;
                     }
                  } else if (strncmp(charptr, "rdata", 5) == 0) {
                     if (!closing_tag) {
                        if (rdata_begin == 0) {
                           rdata_begin = tag_begin + 6;
                        }
                     } else if (buf_pointer >= 8) {
                        // a closing tag at the start of the buffer has no text before it (CS-3574)
                        rdata_end = buf_pointer - 8;
                     }
                  } else if (strncmp(charptr, "params", 6) == 0) {
                     if (!closing_tag) {
                        if (params_begin == 0) {
                           params_begin = tag_begin + 7;
                        }
                     } else if (buf_pointer >= 9) {
                        // a closing tag at the start of the buffer has no text before it (CS-3574)
                        params_end = buf_pointer - 9;
                     }
                  }
               }
         }
         buf_pointer++;
      }

      /* get version */
      if (version_begin > 0 && version_begin < buffer_length) {
         version = XmlScanner::version((char *) &(buffer[version_begin]), buffer_length - version_begin);
      }

      /* get cs_condition */
      if (cs_begin > 0 && cs_end >= cs_begin) {
         unsigned long i = cs_begin;
         std::string condition;
         if (!XmlScanner::quoted_value(buffer, i, cs_end, condition)) {
            DPRINTF_LAYER(COMMD_LAYER, "cs condition too long");
            return CL_RETVAL_UNKNOWN;
         }

         // an unknown condition leaves CL_CRM_CS_UNDEFINED
         cs_condition = connection_status_of(condition);
         // the text follows the '>' of the opening tag, it is kept in full (CS-3574)
         i++;
         // up to the first NUL, the parser writes one over every '>' it passes; the writer escapes every '>' in the
         // text, so only a damaged message is cut there. The escape sequences are resolved (CS-3743).
         const std::string escaped_text = i <= cs_end ? text_until_nul(buffer, i, cs_end) : std::string();
         std::string unescaped_text;
         const int ret_val = XmlText::unescape(escaped_text.c_str(), unescaped_text);
         if (ret_val != CL_RETVAL_OK) {
            return ret_val;
         }
         cs_text = std::move(unescaped_text);
      }

      /* get rdata */
      if (rdata_begin > 0 && rdata_end >= rdata_begin) {
         rdata.emplace();
         if (!XmlScanner::endpoint(buffer, rdata_begin, rdata_end, *rdata)) {
            DPRINTF_LAYER(COMMD_LAYER, "rdata value too long");
            return CL_RETVAL_UNKNOWN;
         }
      }

      /* get env params */
      if (params_begin > 0 && params_end >= params_begin) {
         // kept in full, it was cut at 254 characters before CS-3574. Unescaped as a whole since CS-3743: the escape
         // sequences contain neither the ':' between two parameters nor the '=' between name and value, and resolve
         // to neither, so splitting the unescaped text gives the same parameters as unescaping each part of the split.
         // A ':' or '=' in a name or value cannot be sent, as before.
         const std::string escaped_params = text_until_nul(buffer, params_begin, params_end);
         std::string unescaped_params;
         const int ret_val = XmlText::unescape(escaped_params.c_str(), unescaped_params);
         if (ret_val != CL_RETVAL_OK) {
            return ret_val;
         }
         params = std::move(unescaped_params);
      }

      formats = "not supported";
#if CL_DO_XML_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(version)));
      DPRINTF_LAYER(COMMD_LAYER, "cs_condition: %d", (int)cs_condition);
      DPRINTF_LAYER(COMMD_LAYER, "cs_text: %s", ocs::uti::or_null(XmlScanner::text(cs_text)));
      DPRINTF_LAYER(COMMD_LAYER, "formats: %s", formats.c_str());
      if (rdata) {
         DPRINTF_LAYER(COMMD_LAYER, "rdata->host: %s", rdata->comp_host.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "rdata->comp: %s", rdata->comp_name.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "rdata->id: %d", (int)rdata->comp_id);
      }
      DPRINTF_LAYER(COMMD_LAYER, "params: %s", ocs::uti::or_null(XmlScanner::text(params)));
#endif

      return CL_RETVAL_OK;
   }

   /**
    * @brief Write the GMSH and this CRM into a buffer
    *
    * The condition is the string `cs_condition` maps to and written as it is. The status text, the host and
    * component name and the parameters are escaped with XmlText::escape() (CS-3743). The CRM is formatted first
    * and sized from what was formatted, the GMSH announcing that size likewise. An unset `cs_text` or `params` is
    * refused as the former writer refused a nullptr text or parameter list; the commlib always sets both, an empty
    * parameter list as the empty string.
    *
    * @param buffer the write buffer of the connection
    * @param buffer_size its size
    * @param[out] result receives the formatted sizes, also on an overflow, and the snprintf() results
    * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for an undefined or out of range `cs_condition` or an unset `cs_text`,
    *         `rdata` or `params`, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if GMSH and CRM do not fit with a terminating
    *         NUL, #CL_RETVAL_UNKNOWN if either could not be formatted; nothing is written then
    */
   int ConnectResponse::format(unsigned char *buffer, const unsigned long buffer_size, FormatResult &result) const {
      result = FormatResult{};

      const char *const connection_status = connection_status_name(cs_condition);
      if (connection_status == nullptr || !cs_text || !rdata || !params) {
         return CL_RETVAL_PARAMS;
      }

      std::string xml_status_text;
      std::string xml_host;
      std::string xml_comp;
      std::string xml_params;
      int ret_val = XmlText::escape(cs_text->c_str(), xml_status_text);
      if (ret_val == CL_RETVAL_OK) {
         ret_val = XmlText::escape_endpoint(*rdata, xml_host, xml_comp);
      }
      if (ret_val == CL_RETVAL_OK) {
         ret_val = XmlText::escape(params->c_str(), xml_params);
      }
      if (ret_val != CL_RETVAL_OK) {
         return ret_val;
      }

      // the format is a literal in the call, so that -Wformat checks the arguments
      int message_length = -1;
      const ocs::ByteBuffer message = XmlText::format_payload(&message_length,
                                                              "<crm version=\"%s\"><cs condition=\"%s\">%s</cs>"
                                                              "<rdata host=\"%s\" comp=\"%s\" id=\"%lu\"></rdata>"
                                                              "<params>%s</params></crm>",
                                                              CRM_VERSION,
                                                              connection_status,
                                                              xml_status_text.c_str(),
                                                              xml_host.c_str(),
                                                              xml_comp.c_str(),
                                                              rdata->comp_id,
                                                              xml_params.c_str());
      return write_with_gmsh(message, message_length, buffer, buffer_size, result);
   }

} // namespace ocs::comm
