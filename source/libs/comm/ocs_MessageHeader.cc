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
 * @brief The GMSH and the MIH of the commlib: parsers, writers and the MIH value names (CS-3741, moved from
 *        cl_xml_parsing.cc and ocs_XmlText.cc)
 */

#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_util.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlText.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log every parsed field of every MIH
 *
 * Off by default; useful only when a peer sends XML this parser rejects. The same switch exists in
 * cl_xml_parsing.cc for the other messages.
 */
#define CL_DO_XML_DEBUG 0

namespace {

   /** @brief Protocol version this side writes into the MIH */
   constexpr const char *MIH_VERSION = "0.1";
   /** @brief Length of the MIH format string without its parameters, for sizing the buffer */
   constexpr unsigned long MIH_SIZE = 87;

   constexpr const char *MIH_ACK_TYPE_NAK = "nak";   ///< Acknowledge type `nak`: not acknowledged at all
   /// Acknowledge type `ack`: acknowledged once the commlib has read it
   constexpr const char *MIH_ACK_TYPE_ACK = "ack";
   /// Acknowledge type `sync`: acknowledged only after the application took **and** processed it
   constexpr const char *MIH_ACK_TYPE_SYNC = "sync";

   constexpr const char *MIH_DATA_FORMAT_BIN = "bin";     ///< Payload is binary
   constexpr const char *MIH_DATA_FORMAT_XML = "xml";     ///< Payload is XML
   constexpr const char *MIH_DATA_FORMAT_AM = "am";       ///< Not payload: this message is an AM
   constexpr const char *MIH_DATA_FORMAT_SIM = "sim";     ///< Not payload: this message is a SIM
   constexpr const char *MIH_DATA_FORMAT_SIRM = "sirm";   ///< Not payload: this message is a SIRM
   constexpr const char *MIH_DATA_FORMAT_CCM = "ccm";     ///< Not payload: this message is a CCM
   constexpr const char *MIH_DATA_FORMAT_CCRM = "ccrm";   ///< Not payload: this message is a CCRM
   constexpr const char *MIH_DATA_FORMAT_CM = "cm";       ///< Not payload: this message is a CM
   constexpr const char *MIH_DATA_FORMAT_CRM = "crm";     ///< Not payload: this message is a CRM

} // namespace

namespace ocs::comm {

   /**
    * @brief Parse the length prefix out of a buffer into this header
    *
    * Without a buffer nothing is changed. Since CS-3741 the header is the object itself, so the former check for a
    * missing header is gone.
    *
    * @param buffer the received bytes, with one more byte behind @p buffer_length, which is read too
    * @param buffer_length how many
    * @param[out] used_buffer_length receives how much of the buffer was consumed, 0 if the GMSH is not closed
    * @return #CL_RETVAL_OK, also for a damaged GMSH; #CL_RETVAL_PARAMS for no buffer
    */
   int GeneralHeader::parse(unsigned char *buffer, unsigned long buffer_length, unsigned long &used_buffer_length) {

      unsigned long buf_pointer = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long dl_begin = 0;
      unsigned long dl_end = 0;
      bool closing_tag;

      if (buffer == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      dl = 0;
      used_buffer_length = 0;

      while (buf_pointer <= buffer_length) {
         switch (buffer[buf_pointer]) {
            case '<':
               tag_begin = buf_pointer + 1;
               break;
            case '>':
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
                  if (closing_tag && strcmp(charptr, "gmsh") == 0) {
                     if (used_buffer_length == 0) {
                        used_buffer_length = buf_pointer + 1;
                     }
                     buf_pointer++;
                     break;
                  } else if (strcmp(charptr, "dl") == 0) {
                     if (!closing_tag) {
                        dl_begin = buf_pointer + 1;
                     } else {
                        dl_end = buf_pointer - 1;
                     }
                  }
               }
               break;
         }
         buf_pointer++;
      }

      if (dl_begin > 0 && dl_end >= dl_begin) {
         char *charptr = (char *) &(buffer[dl_begin]);
         buffer[dl_end] = '\0';
         dl = cl_util_get_ulong_value(charptr);
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief Write a GMSH announcing a message of the given length into a buffer
    * @param buffer the write buffer
    * @param buffer_size its size
    * @param message_length the byte length of the message that follows
    * @return what snprintf() returned: the real length of the GMSH
    */
   int GeneralHeader::format(unsigned char *buffer, const unsigned long buffer_size,
                             const unsigned long message_length) {
      // The format string stays a literal in the call, so that -Wformat checks the arguments
      return snprintf(reinterpret_cast<char *>(buffer), buffer_size, "<gmsh><dl>%lu</dl></gmsh>", message_length);
   }

   /**
    * @brief Parse a message information header out of a buffer into this header
    *
    * The `df` and `mat` strings are compared with the strings the writer uses; `cm` and `crm` are written but not
    * known to the parser, which leaves #CL_MIH_DF_UNDEFINED for them.
    *
    * @param buffer the received bytes
    * @param buffer_length how many
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code; the header is
    *         reset to its defaults first, a failed parse may leave it partly filled
    */
   int MessageInfoHeader::parse(unsigned char *buffer, unsigned long buffer_length) {
      unsigned long buf_pointer = 0;
      int in_tag = 0;
      unsigned long tag_begin = 0;
      unsigned long tag_end = 0;
      unsigned long version_begin = 0;

      unsigned long mid_begin = 0;
      unsigned long mid_end = 0;
      unsigned long dl_begin = 0;
      unsigned long dl_end = 0;
      unsigned long df_begin = 0;
      unsigned long df_end = 0;
      unsigned long mat_begin = 0;
      unsigned long mat_end = 0;
      unsigned long mtag_begin = 0;
      unsigned long mtag_end = 0;
      unsigned long rid_begin = 0;
      unsigned long rid_end = 0;
      bool closing_tag;

      *this = MessageInfoHeader{};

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
                  } else if (strcmp(charptr, "dl") == 0) {
                     if (!closing_tag) {
                        dl_begin = tag_end + 2;
                     } else {
                        dl_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "df") == 0) {
                     if (!closing_tag) {
                        df_begin = tag_end + 2;
                     } else {
                        df_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "mat") == 0) {
                     if (!closing_tag) {
                        mat_begin = tag_end + 2;
                     } else {
                        mat_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "tag") == 0) {
                     if (!closing_tag) {
                        mtag_begin = tag_end + 2;
                     } else {
                        mtag_end = tag_begin - 1;
                     }
                  } else if (strcmp(charptr, "rid") == 0) {
                     if (!closing_tag) {
                        rid_begin = tag_end + 2;
                     } else {
                        rid_end = tag_begin - 1;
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


      /* get mid */
      if (mid_begin > 0 && mid_end >= mid_begin) {
         char *charptr = (char *) &(buffer[mid_begin]);
         buffer[mid_end] = '\0';
         mid = cl_util_get_ulong_value(charptr);
      }

      /* get tag */
      if (mtag_begin > 0 && mtag_end >= mtag_begin) {
         char *charptr = (char *) &(buffer[mtag_begin]);
         buffer[mtag_end] = '\0';
         tag = cl_util_get_ulong_value(charptr);
      }

      /* get rid */
      if (rid_begin > 0 && rid_end >= rid_begin) {
         char *charptr = (char *) &(buffer[rid_begin]);
         buffer[rid_end] = '\0';
         rid = cl_util_get_ulong_value(charptr);
      }

      /* get dl */
      if (dl_begin > 0 && dl_end >= dl_begin) {
         char *charptr = (char *) &(buffer[dl_begin]);
         buffer[dl_end] = '\0';
         dl = cl_util_get_ulong_value(charptr);
      }

      /* get df */
      if (df_begin > 0 && df_end >= df_begin) {
         char *charptr = (char *) &(buffer[df_begin]);

         buffer[df_end] = '\0';
         if (strcmp(MIH_DATA_FORMAT_BIN, charptr) == 0) {
            df = CL_MIH_DF_BIN;
         } else if (strcmp(MIH_DATA_FORMAT_AM, charptr) == 0) {
            df = CL_MIH_DF_AM;
         } else if (strcmp(MIH_DATA_FORMAT_CCM, charptr) == 0) {
            df = CL_MIH_DF_CCM;
         } else if (strcmp(MIH_DATA_FORMAT_CCRM, charptr) == 0) {
            df = CL_MIH_DF_CCRM;
         } else if (strcmp(MIH_DATA_FORMAT_XML, charptr) == 0) {
            df = CL_MIH_DF_XML;
         } else if (strcmp(MIH_DATA_FORMAT_SIM, charptr) == 0) {
            df = CL_MIH_DF_SIM;
         } else if (strcmp(MIH_DATA_FORMAT_SIRM, charptr) == 0) {
            df = CL_MIH_DF_SIRM;
         }
      }
      /* get mat */
      if (mat_begin > 0 && mat_end >= mat_begin) {
         char *charptr = (char *) &(buffer[mat_begin]);

         buffer[mat_end] = '\0';
         if (strcmp(MIH_ACK_TYPE_NAK, charptr) == 0) {
            mat = CL_MIH_MAT_NAK;
         } else if (strcmp(MIH_ACK_TYPE_ACK, charptr) == 0) {
            mat = CL_MIH_MAT_ACK;
         } else if (strcmp(MIH_ACK_TYPE_SYNC, charptr) == 0) {
            mat = CL_MIH_MAT_SYNC;
         }
      }

#if CL_DO_XML_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(XmlScanner::text(version)));
      DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)mid);
      DPRINTF_LAYER(COMMD_LAYER, "dl: %d", (int)dl);
      DPRINTF_LAYER(COMMD_LAYER, "df: %s", ocs::comm::mih_data_format_name(df));
      DPRINTF_LAYER(COMMD_LAYER, "mat: %s", ocs::uti::or_null(ocs::comm::ack_type_name(mat)));
      DPRINTF_LAYER(COMMD_LAYER, "tag: %d", (int)tag);
      DPRINTF_LAYER(COMMD_LAYER, "rid: %d", (int)rid);
#endif

      if (dl > ocs::comm::MAX_MESSAGE_LENGTH) {
         return CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR;
      }

      return CL_RETVAL_OK;
   }

   /**
    * @brief Size this MIH and write the GMSH announcing it into a buffer
    *
    * The MIH is sized from `MIH_SIZE` plus the lengths of its values, the GMSH from GeneralHeader::MIN_SIZE plus
    * the length of that size.
    *
    * @param buffer the write buffer of the connection
    * @param buffer_size its size
    * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() result of the GMSH;
    *             `message_written` stays -1
    * @return #CL_RETVAL_OK, or #CL_RETVAL_STREAM_BUFFER_OVERFLOW if the MIH or the GMSH does not fit with a
    *         terminating NUL; nothing is written then
    */
   int MessageInfoHeader::format_with_gmsh(unsigned char *buffer, const unsigned long buffer_size,
                                           FormatResult &result) const {
      result = FormatResult{};
      unsigned long mih_message_size = MIH_SIZE;
      mih_message_size += cl_util_get_ulong_number_length(mid);
      mih_message_size += cl_util_get_ulong_number_length(dl);
      mih_message_size += strlen(mih_data_format_name(df));
      mih_message_size += strlen(ack_type_name(mat));
      mih_message_size += cl_util_get_ulong_number_length(tag);
      mih_message_size += cl_util_get_ulong_number_length(rid);
      result.message_size = mih_message_size;

      if (buffer_size < (mih_message_size + 1)) {
         return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
      }

      const unsigned long gmsh_message_size =
         GeneralHeader::MIN_SIZE + cl_util_get_ulong_number_length(mih_message_size);
      result.gmsh_size = gmsh_message_size;
      if (buffer_size < (gmsh_message_size + 1)) {
         return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
      }
      result.gmsh_written = GeneralHeader::format(buffer, buffer_size, mih_message_size);
      return CL_RETVAL_OK;
   }

   /**
    * @brief Write this MIH into a buffer, with this side's protocol version
    * @param buffer the write buffer of the connection
    * @param buffer_size its size
    * @return what snprintf() returned: the real length of the MIH
    */
   int MessageInfoHeader::format(unsigned char *buffer, const unsigned long buffer_size) const {
      return snprintf(reinterpret_cast<char *>(buffer),
                      buffer_size,
                      // a literal in the call, so that -Wformat checks the arguments
                      "<mih version=\"%s\"><mid>%lu</mid><dl>%lu</dl><df>%s</df><mat>%s</mat>"
                      "<tag>%lu</tag><rid>%lu</rid></mih>",
                      MIH_VERSION,
                      mid,
                      dl,
                      mih_data_format_name(df),
                      ack_type_name(mat),
                      tag,
                      rid);
   }

   /** @brief The `mat` string a #cl_xml_ack_type_t is written as
    * @param mat the value
    * @return the string that goes into the MIH, e.g. `"ack"`; `"undefined"` for #CL_MIH_MAT_UNDEFINED and for a
    *         value out of range
    */
   const char *ack_type_name(cl_xml_ack_type_t mat) {
      switch (mat) {
         case CL_MIH_MAT_NAK:
            return MIH_ACK_TYPE_NAK;
         case CL_MIH_MAT_ACK:
            return MIH_ACK_TYPE_ACK;
         case CL_MIH_MAT_SYNC:
            return MIH_ACK_TYPE_SYNC;
         case CL_MIH_MAT_UNDEFINED:
            return "undefined";
      }
      return "undefined";
   }

   /** @brief The `df` string a #cl_xml_mih_data_format_t is written as
    * @param df the value
    * @return the string that goes into the MIH, e.g. `"bin"`; `"undefined"` for #CL_MIH_DF_UNDEFINED and for a
    *         value out of range
    */
   const char *mih_data_format_name(cl_xml_mih_data_format_t df) {
      switch (df) {
         case CL_MIH_DF_BIN:
            return MIH_DATA_FORMAT_BIN;
         case CL_MIH_DF_XML:
            return MIH_DATA_FORMAT_XML;
         case CL_MIH_DF_AM:
            return MIH_DATA_FORMAT_AM;
         case CL_MIH_DF_SIM:
            return MIH_DATA_FORMAT_SIM;
         case CL_MIH_DF_SIRM:
            return MIH_DATA_FORMAT_SIRM;
         case CL_MIH_DF_CCM:
            return MIH_DATA_FORMAT_CCM;
         case CL_MIH_DF_CCRM:
            return MIH_DATA_FORMAT_CCRM;
         case CL_MIH_DF_CM:
            return MIH_DATA_FORMAT_CM;
         case CL_MIH_DF_CRM:
            return MIH_DATA_FORMAT_CRM;
         case CL_MIH_DF_UNDEFINED:
            return "undefined";
      }
      return "undefined";
   }

} // namespace ocs::comm
