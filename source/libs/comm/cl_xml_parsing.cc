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
 * @brief The commlib's wire protocol: nine XML messages and their parsers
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
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @def CL_DO_XML_DEBUG
 * @brief Log every parse step of every message
 *
 * Off by default; useful only when a peer sends XML this parser rejects.
 */
#define CL_DO_XML_DEBUG 0

/** @brief One entry of the XML escape table
 *
 * The length is stored rather than measured because the table is walked for
 * every character of every message.
 */
struct cl_xml_sequence_t {
   char character;          ///< The character in a plain string
   const char *sequence;    ///< What it is written as in XML
   int sequence_length;     ///< Length of `sequence`, precomputed
};

/* 
 * sequence array for XML escape sequences (used by cl_com_transformXML2String()
 * and cl_com_transformString2XML(). The first character has to be an "&" for sequence.
 * This is because cl_com_transformXML2String() is only checking for "&" characters when
 * parsing XML string in order to find sequences.
 */
/** @brief Number of entries in the XML escape table
 *
 * @warning Must match `cl_com_sequence_array`; nothing checks it.
 */
#define CL_XML_SEQUENCE_ARRAY_SIZE 8
static const cl_xml_sequence_t cl_com_sequence_array[CL_XML_SEQUENCE_ARRAY_SIZE] = {
        {'\n', "&#x0D;", 6}, /* carriage return */
        {'\r', "&#x0A;", 6}, /* linefeed */
        {'\t', "&#x09;", 6}, /* tab */
        {'&',  "&amp;",  5}, /* amp */
        {'<',  "&lt;",   4}, /* lower than */
        {'>',  "&gt;",   4}, /* greater than */
        {'"',  "&quot;", 6}, /* quote */
        {'\'', "&apos;", 6}  /* apostrophe */
};

/** @brief Length of the longest sequence in `cl_com_sequence_array`: an escaped text is at most this many times
 *         longer than the plain one
 */
static constexpr std::size_t OCS_XML_LONGEST_SEQUENCE = 6;


static bool cl_xml_parse_is_version(const char *buffer, unsigned long start, unsigned long buffer_length);

/** @brief Extract the value of an XML version="..." attribute from a buffer
 *
 * The last byte of the given range is set to `'\0'`, and the characters up to the next double quote are the value.
 * Hardened against a zero/underflowed @p buffer_length, which once caused an out-of-bounds write at
 * charptr[buffer_length - 1] (CWE-787/CWE-191, CS-2343); the callers additionally clamp version_begin <
 * buffer_length so the length can never underflow.
 *
 * @param charptr       pointer to the first character after version="
 * @param buffer_length number of valid bytes available at charptr
 * @return the value, which may be empty, or no value if there is no closing quote or no byte to read
 */
static std::optional<std::string> ocs_xml_parse_version(char *charptr, const unsigned long buffer_length) {
   if (charptr == nullptr || buffer_length == 0) {
      return std::nullopt;
   }
   charptr[buffer_length - 1] = '\0';
   if (const char *sign = strchr(charptr, '"'); sign != nullptr) {
      return std::string(charptr, sign - charptr);
   }
   return std::nullopt;
}

#if CL_DO_XML_DEBUG
/** @brief A parsed text field for the log
 * @param value the field
 * @return the text, or nullptr if the field is not set
 */
static const char *ocs_xml_text(const std::optional<std::string> &value) {
   return value ? value->c_str() : nullptr;
}
#endif

/**
 * @brief Convert xml escape sequences to string
 *
 * Converts a xml string into standard string witout XML escape sequences.
 *
 * @code
 * Character      XML escape sequence        name
 *   '\n'         "&#x0D;"                   carriage return
 *   '\r'         "&#x0A;"                   linefeed
 *   '\t'         "&#x09;"                   tab
 *   '&'          "&amp;"                    amp
 *   '<'          "&lt;"                     lower than
 *   '>'          "&gt;"                     greater than
 *   '"'          "&quot;"                   quote
 *   '\''         "&apos;"                   apostrophe
 * @endcode
 *
 * @warning The first two rows are **swapped**, here and in
 *          `cl_com_sequence_array` that they describe: `'\n'` is linefeed
 *          (0x0A) and `'\r'` is carriage return (0x0D), but the array maps
 *          `'\n'` to `&#x0D;` and `'\r'` to `&#x0A;`. Two commlib peers
 *          round-trip correctly because both ends use the same table, which
 *          is why this has never shown up - but the XML on the wire carries
 *          the wrong character, and anything else reading it sees a carriage
 *          return where a newline was meant.
 *
 * An `&` that starts none of the sequences is dropped, the characters after it are kept.
 *
 * @param input xml sequence string
 * @param output receives the input with the xml escape sequences converted to standard string characters,
 *        replacing what it held
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if input or output is nullptr
 *
 * @note MT-NOTE: cl_com_transformXML2String() is MT safe
 *
 * @see #cl_com_transformString2XML
 */
int cl_com_transformXML2String(const char *input, std::string *output) {
   if (input == nullptr || output == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const int input_length = strlen(input);

   output->clear();
   /* since output is shorter than input we don't calculate the output length */
   output->reserve(input_length);

   for (int i = 0; i < input_length; i++) {
      if (input[i] == '&') {
         /* found possible escape sequence */
         for (int s = 0; s < CL_XML_SEQUENCE_ARRAY_SIZE; s++) {
            int matched = 0;
            for (int seq_count = 0;
                 i + seq_count < input_length && seq_count < cl_com_sequence_array[s].sequence_length; seq_count++) {
               if (input[i + seq_count] != cl_com_sequence_array[s].sequence[seq_count]) {
                  break;
               }
               if (seq_count + 1 == cl_com_sequence_array[s].sequence_length) {
                  /* match */
                  output->push_back(cl_com_sequence_array[s].character);
                  i += cl_com_sequence_array[s].sequence_length - 1;
                  matched = 1;
                  break;
               }
            }
            if (matched == 1) {
               break;
            }
         }
         continue;
      }
      output->push_back(input[i]);
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Convert special chars to escape sequences
 *
 * This function will parse the input char string and replace the character
 * by escape sequences in the output string.
 *
 * @param input input string without xml escape sequences
 * The mapping it applies:
 *
 * @code
 * Character      XML escape sequence        name
 *   '\n'         "&#x0D;"                   carriage return
 *   '\r'         "&#x0A;"                   linefeed
 *   '\t'         "&#x09;"                   tab
 *   '&'          "&amp;"                    amp
 *   '<'          "&lt;"                     lower than
 *   '>'          "&gt;"                     greater than
 *   '"'          "&quot;"                   quote
 *   '\''         "&apos;"                   apostrophe
 * @endcode
 *
 * @warning The first two rows are **swapped**, here and in
 *          `cl_com_sequence_array` that they describe: `'\n'` is linefeed
 *          (0x0A) and `'\r'` is carriage return (0x0D), but the array maps
 *          `'\n'` to `&#x0D;` and `'\r'` to `&#x0A;`. Two commlib peers
 *          round-trip correctly because both ends use the same table, which
 *          is why this has never shown up - but the XML on the wire carries
 *          the wrong character, and anything else reading it sees a carriage
 *          return where a newline was meant.
 *
 * @param output receives the escaped string, replacing what it held
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if input or output is nullptr
 *
 * @note MT-NOTE: cl_com_transformString2XML() is MT safe
 *
 * @see #cl_com_transformXML2String
 */
int cl_com_transformString2XML(const char *input, std::string *output) {
   if (input == nullptr || output == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const int input_length = strlen(input);

   output->clear();
   /* reserve the double size of the original string and hope that it does not have to grow */
   output->reserve(input_length * 2);
   for (int i = 0; i < input_length; i++) {
      const char *sequence = nullptr;
      for (const cl_xml_sequence_t &entry : cl_com_sequence_array) {
         if (input[i] == entry.character) {
            sequence = entry.sequence;
            break;
         }
      }

      if (sequence != nullptr) {
         output->append(sequence);
      } else {
         output->push_back(input[i]);
      }
   }
   return CL_RETVAL_OK;
}

/** @brief The `mat` string a #cl_xml_ack_type_t is written as
 * @param mat the value
 * @return the string that goes into the MIH, e.g. `"ack"`
 */
const char *cl_com_get_mih_mat_string(cl_xml_ack_type_t mat) {
   switch (mat) {
      case CL_MIH_MAT_NAK:
         return CL_MIH_MESSAGE_ACK_TYPE_NAK;
      case CL_MIH_MAT_ACK:
         return CL_MIH_MESSAGE_ACK_TYPE_ACK;
      case CL_MIH_MAT_SYNC:
         return CL_MIH_MESSAGE_ACK_TYPE_SYNC;
      case CL_MIH_MAT_UNDEFINED:
         return "undefined";
   }
   return "undefined";
}

/** @brief The `df` string a #cl_xml_mih_data_format_t is written as
 * @param df the value
 * @return the string that goes into the MIH, e.g. `"bin"`
 */
const char *cl_com_get_mih_df_string(cl_xml_mih_data_format_t df) {
   switch (df) {
      case CL_MIH_DF_BIN:
         return CL_MIH_MESSAGE_DATA_FORMAT_BIN;
      case CL_MIH_DF_XML:
         return CL_MIH_MESSAGE_DATA_FORMAT_XML;
      case CL_MIH_DF_AM:
         return CL_MIH_MESSAGE_DATA_FORMAT_AM;
      case CL_MIH_DF_SIM:
         return CL_MIH_MESSAGE_DATA_FORMAT_SIM;
      case CL_MIH_DF_SIRM:
         return CL_MIH_MESSAGE_DATA_FORMAT_SIRM;
      case CL_MIH_DF_CCM:
         return CL_MIH_MESSAGE_DATA_FORMAT_CCM;
      case CL_MIH_DF_CCRM:
         return CL_MIH_MESSAGE_DATA_FORMAT_CCRM;
      case CL_MIH_DF_CM:
         return CL_MIH_MESSAGE_DATA_FORMAT_CM;
      case CL_MIH_DF_CRM:
         return CL_MIH_MESSAGE_DATA_FORMAT_CRM;
      case CL_MIH_DF_UNDEFINED:
         return "undefined";
   }
   return "undefined";
}

/** @brief Parse the length prefix out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param header receives the parsed message
 * @param used_buffer_length receives how much of the buffer was consumed
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_xml_parse_GMSH(unsigned char *buffer, unsigned long buffer_length, cl_com_GMSH_t *header,
                      unsigned long *used_buffer_length) {

   unsigned long buf_pointer = 0;
   unsigned long tag_begin = 0;
   unsigned long tag_end = 0;
   unsigned long dl_begin = 0;
   unsigned long dl_end = 0;
   bool closing_tag;

   if (header == nullptr || buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   header->dl = 0;
   *used_buffer_length = 0;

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
                  if (*used_buffer_length == 0) {
                     *used_buffer_length = buf_pointer + 1;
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
      header->dl = cl_util_get_ulong_value(charptr);
   }
   return CL_RETVAL_OK;
}

/**
 * @brief The text of a range of the message, up to the first NUL in it
 *
 * @param buffer the message
 * @param begin the first position of the text
 * @param end the last position of the text, not before @p begin
 * @return the text
 */
static std::string
ocs_xml_text_until_nul(const unsigned char *const buffer, const unsigned long begin, const unsigned long end) {
   const char *const text = reinterpret_cast<const char *>(&buffer[begin]);
   return {text, strnlen(text, end - begin + 1)};
}

/**
 * @brief Read the next quoted value of an endpoint tag
 *
 * Skips the text up to the next `"`, then reads up to the closing `"`, which is consumed. A value without its
 * closing quote ends at @p end. Like the C strings it replaces, a value ends at a NUL in it. The value is returned
 * as it is on the wire, XML escape sequences are not resolved.
 *
 * @param buffer the message
 * @param[in,out] i the position to start at; set behind the value
 * @param end the last position that belongs to the tag
 * @param[out] value the value
 * @param max_length the most characters the value may have on the wire
 * @return true if a value was read, false if it is longer than @p max_length characters
 */
static bool
ocs_xml_parse_quoted_value(const unsigned char *const buffer, unsigned long &i, const unsigned long end,
                           std::string &value, const std::size_t max_length = ocs::comm::ENDPOINT_MAX_NAME_LENGTH) {
   value.clear();
   bool in_value = false;
   while (i <= end) {
      const char c = static_cast<char>(buffer[i]);
      i++;
      if (c == '\"') {
         if (in_value) {
            break;
         }
         in_value = true;
         continue;
      }
      if (in_value) {
         if (value.size() >= max_length) {
            return false;
         }
         value.push_back(c);
      }
   }
   // the value ends at a NUL in it, the parser writes one over every '>' it passes
   value.resize(strnlen(value.c_str(), value.size()));
   return true;
}

/**
 * @brief Read an escaped name of an endpoint tag and resolve its XML escape sequences
 *
 * The limit applies to the name as it is meant, not to its escaped form on the wire, which may be up to
 * #OCS_XML_LONGEST_SEQUENCE times longer (CS-3743).
 *
 * @param buffer the message
 * @param[in,out] i the position to start at; set behind the value
 * @param end the last position that belongs to the tag
 * @param[out] name the name, unescaped with cl_com_transformXML2String()
 * @return true on success, false if the name is longer than ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters
 */
static bool
ocs_xml_parse_escaped_name(const unsigned char *const buffer, unsigned long &i, const unsigned long end,
                           std::string &name) {
   std::string escaped;
   if (!ocs_xml_parse_quoted_value(buffer, i, end, escaped,
                                   ocs::comm::ENDPOINT_MAX_NAME_LENGTH * OCS_XML_LONGEST_SEQUENCE) ||
       cl_com_transformXML2String(escaped.c_str(), &name) != CL_RETVAL_OK) {
      return false;
   }
   return name.size() <= ocs::comm::ENDPOINT_MAX_NAME_LENGTH;
}

/**
 * @brief Read the host, the component name and the component id of an endpoint tag
 *
 * Until CS-3574 a value was cut at 254 characters and its rest shifted the following values. Host and component
 * name are unescaped since CS-3743, the writers escape them.
 *
 * @param buffer the message
 * @param begin the first position of the tag's attributes
 * @param end the last position of the tag's attributes
 * @param[out] endpoint receives host, name and id
 * @return true on success, false if a name is longer than ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters once
 *         unescaped, or the id longer than that on the wire
 */
static bool
ocs_xml_parse_endpoint(const unsigned char *const buffer, const unsigned long begin, const unsigned long end,
                       cl_com_endpoint_t &endpoint) {
   unsigned long i = begin;
   std::string id;
   if (!ocs_xml_parse_escaped_name(buffer, i, end, endpoint.comp_host) ||
       !ocs_xml_parse_escaped_name(buffer, i, end, endpoint.comp_name) ||
       !ocs_xml_parse_quoted_value(buffer, i, end, id)) {
      return false;
   }
   endpoint.comp_id = cl_util_get_ulong_value(id.c_str());
   return true;
}

/** @brief Parse a client's connect message out of a buffer
 *
 * Host and component names of `dst` and `rdata` are unescaped (CS-3743).
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message, which a failed parse may
 *            leave partly filled
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code
 */
int ocs_xml_parse_cm(unsigned char *buffer, unsigned long buffer_length, cl_com_CM_t &message) {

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

   message = cl_com_CM_t{};

   if (buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   while (buf_pointer < buffer_length) {
      switch (buffer[buf_pointer]) {
         case '=':
            if (in_tag == 1) {
               if (version_begin == 0 &&
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      if (strcmp("bin", charptr) == 0) {
         message.df = CL_CM_DF_BIN;
      } else if (strcmp("xml", charptr) == 0) {
         message.df = CL_CM_DF_XML;
      }
   }

   if (ct_begin > 0 && ct_end >= ct_begin) {
      char *charptr = (char *) &(buffer[ct_begin]);
      buffer[ct_end] = '\0';
      if (strcmp(CL_CONNECT_MESSAGE_DATA_FLOW_STREAM, charptr) == 0) {
         message.ct = CL_CM_CT_STREAM;
      } else if (strcmp(CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE, charptr) == 0) {
         message.ct = CL_CM_CT_MESSAGE;
      }
   }

   if (port_begin > 0 && port_end >= port_begin) {
      char *charptr = (char *) &(buffer[port_begin]);
      buffer[port_end] = '\0';
      message.port = cl_util_get_ulong_value(charptr);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "port information undefined");
      return CL_RETVAL_UNKNOWN;
   }

   if (autoclose_begin > 0 && autoclose_end >= autoclose_begin) {
      char *charptr = (char *) &(buffer[autoclose_begin]);
      buffer[autoclose_end] = '\0';
      if (strcmp(CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED, charptr) == 0) {
         message.ac = CL_CM_AC_ENABLED;
      } else if (strcmp(CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED, charptr) == 0) {
         message.ac = CL_CM_AC_DISABLED;
      }
   }

   /* get version */
   if (version_begin > 0 && version_begin < buffer_length) {
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
      if (!message.version) {
         DPRINTF_LAYER(COMMD_LAYER, "version information undefined");
         return CL_RETVAL_UNKNOWN;
      }
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no version information found");
      return CL_RETVAL_UNKNOWN;
   }

   if (message.df == CL_CM_DF_UNDEFINED) {
      DPRINTF_LAYER(COMMD_LAYER, "data format undefined");
      return CL_RETVAL_UNKNOWN;
   }

   if (message.ct == CL_CM_CT_UNDEFINED) {
      DPRINTF_LAYER(COMMD_LAYER, "connection type undefined");
      return CL_RETVAL_UNKNOWN;
   }

   if (message.ac == CL_CM_AC_UNDEFINED) {
      DPRINTF_LAYER(COMMD_LAYER, "autoclose option undefined");
      return CL_RETVAL_UNKNOWN;
   }

   /* get rdata */
   if (rdata_begin > 0 && rdata_end >= rdata_begin) {
      message.rdata.emplace();
      if (!ocs_xml_parse_endpoint(buffer, rdata_begin, rdata_end, *message.rdata)) {
         DPRINTF_LAYER(COMMD_LAYER, "rdata value too long");
         return CL_RETVAL_UNKNOWN;
      }
   }

   /* get dst data */
   if (dst_begin > 0 && dst_end >= dst_begin) {
      message.dst.emplace();
      if (!ocs_xml_parse_endpoint(buffer, dst_begin, dst_end, *message.dst)) {
         DPRINTF_LAYER(COMMD_LAYER, "dst value too long");
         return CL_RETVAL_UNKNOWN;
      }
   }

   /* check complete return structure of dst and rdata */
   // the names of a parsed endpoint are always set, an absent one is the empty string
   if (!message.dst) {
      DPRINTF_LAYER(COMMD_LAYER, "dst information not set");
      return CL_RETVAL_UNKNOWN;
   }
   if (!message.rdata) {
      DPRINTF_LAYER(COMMD_LAYER, "rdata information not set");
      return CL_RETVAL_UNKNOWN;
   }
   return CL_RETVAL_OK;
}

/** @brief Parse a CM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_cm() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_cm() returns
 */
int cl_xml_parse_CM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_CM_t>();
   return ocs_xml_parse_cm(buffer, buffer_length, *message);
}

/** @brief Parse a service's connect answer out of a buffer
 *
 * The status text, the host and component name of `rdata` and the parameters are unescaped (CS-3743); the
 * parameters are left as one `name=value:name=value` string for cl_com_connection_complete_request() to split.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message, which a failed parse may
 *            leave partly filled
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code
 */
int ocs_xml_parse_crm(unsigned char *buffer, unsigned long buffer_length, cl_com_CRM_t &message) {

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

   message = cl_com_CRM_t{};

   if (buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   while (buf_pointer < buffer_length) {
      switch (buffer[buf_pointer]) {
         case '=':
            if (in_tag == 1) {
               if (version_begin == 0 &&
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

   /* get cs_condition */
   if (cs_begin > 0 && cs_end >= cs_begin) {
      unsigned long i = cs_begin;
      std::string condition;
      if (!ocs_xml_parse_quoted_value(buffer, i, cs_end, condition)) {
         DPRINTF_LAYER(COMMD_LAYER, "cs condition too long");
         return CL_RETVAL_UNKNOWN;
      }

      if (condition == CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK) {
         message.cs_condition = CL_CRM_CS_CONNECTED;
      } else if (condition == CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED) {
         message.cs_condition = CL_CRM_CS_DENIED;
      } else if (condition == CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_UNSUP_DATA_FORMAT) {
         message.cs_condition = CL_CRM_CS_UNSUPPORTED;
      } else if (condition == CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_UNIQUE) {
         message.cs_condition = CL_CRM_CS_ENDPOINT_NOT_UNIQUE;
      } else if (condition == CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_READY) {
         message.cs_condition = CL_CRM_CS_NOT_READY;
      }
      // the text follows the '>' of the opening tag, it is kept in full (CS-3574)
      i++;
      // up to the first NUL, the parser writes one over every '>' it passes; the writer escapes every '>' in the
      // text, so only a damaged message is cut there. The escape sequences are resolved (CS-3743).
      const std::string escaped_text = i <= cs_end ? ocs_xml_text_until_nul(buffer, i, cs_end) : std::string();
      std::string cs_text;
      const int ret_val = cl_com_transformXML2String(escaped_text.c_str(), &cs_text);
      if (ret_val != CL_RETVAL_OK) {
         return ret_val;
      }
      message.cs_text = std::move(cs_text);
   }

   /* get rdata */
   if (rdata_begin > 0 && rdata_end >= rdata_begin) {
      message.rdata.emplace();
      if (!ocs_xml_parse_endpoint(buffer, rdata_begin, rdata_end, *message.rdata)) {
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
      const std::string escaped_params = ocs_xml_text_until_nul(buffer, params_begin, params_end);
      std::string params;
      const int ret_val = cl_com_transformXML2String(escaped_params.c_str(), &params);
      if (ret_val != CL_RETVAL_OK) {
         return ret_val;
      }
      message.params = std::move(params);
   }

   message.formats = "not supported";
#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "cs_condition: %d", (int)message.cs_condition);
   DPRINTF_LAYER(COMMD_LAYER, "cs_text: %s", ocs::uti::or_null(ocs_xml_text(message.cs_text)));
   DPRINTF_LAYER(COMMD_LAYER, "formats: %s", message.formats.c_str());
   if (message.rdata) {
      DPRINTF_LAYER(COMMD_LAYER, "rdata->host: %s", message.rdata->comp_host.c_str());
      DPRINTF_LAYER(COMMD_LAYER, "rdata->comp: %s", message.rdata->comp_name.c_str());
      DPRINTF_LAYER(COMMD_LAYER, "rdata->id: %d", (int)message.rdata->comp_id);
   }
   DPRINTF_LAYER(COMMD_LAYER, "params: %s", ocs::uti::or_null(ocs_xml_text(message.params)));
#endif

   return CL_RETVAL_OK;
}

/** @brief Parse a CRM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_crm() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_crm() returns
 */
int cl_xml_parse_CRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CRM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_CRM_t>();
   return ocs_xml_parse_crm(buffer, buffer_length, *message);
}

/** @brief Test whether the tag starting at @p start contains "version".
 *
 * Scans the tag (until '>' or the end of the buffer) for the literal
 * "version". The 7-byte compare is bounded by @p buffer_length so it cannot
 * read past the end of the untrusted buffer (CWE-125, CS-2343).
 *
 * @param buffer         the message buffer
 * @param start          index of the first character after the opening '<'
 * @param buffer_length  number of valid bytes in @p buffer
 * @return true if a "version" attribute name is present in the tag
 */
static bool cl_xml_parse_is_version(const char *buffer, unsigned long start, unsigned long buffer_length) {
   unsigned long i = 0;
   bool found = false;

   if (buffer != nullptr) {
      for (i = start; (i < buffer_length) && (buffer[i] != '>'); i++) {
         /* check for version string in tag - bound the 7-byte compare */
         if (i + 7 <= buffer_length && strncmp(&buffer[i], "version", 7) == 0) {
            found = true;
            break;
         }
      }
   }
   return found;
}

/** @brief Parse a message information header out of a buffer
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param[out] message reset to its defaults first, then receives the parsed message, which a failed parse may
 *            leave partly filled
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code
 */
int ocs_xml_parse_mih(unsigned char *buffer, unsigned long buffer_length, cl_com_MIH_t &message) {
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

   message = cl_com_MIH_t{};

   if (buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   while (buf_pointer < buffer_length) {
      switch (buffer[buf_pointer]) {
         case '=':
            if (in_tag == 1) {
               if (version_begin == 0 &&
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }


   /* get mid */
   if (mid_begin > 0 && mid_end >= mid_begin) {
      char *charptr = (char *) &(buffer[mid_begin]);
      buffer[mid_end] = '\0';
      message.mid = cl_util_get_ulong_value(charptr);
   }

   /* get tag */
   if (mtag_begin > 0 && mtag_end >= mtag_begin) {
      char *charptr = (char *) &(buffer[mtag_begin]);
      buffer[mtag_end] = '\0';
      message.tag = cl_util_get_ulong_value(charptr);
   }

   /* get rid */
   if (rid_begin > 0 && rid_end >= rid_begin) {
      char *charptr = (char *) &(buffer[rid_begin]);
      buffer[rid_end] = '\0';
      message.rid = cl_util_get_ulong_value(charptr);
   }

   /* get dl */
   if (dl_begin > 0 && dl_end >= dl_begin) {
      char *charptr = (char *) &(buffer[dl_begin]);
      buffer[dl_end] = '\0';
      message.dl = cl_util_get_ulong_value(charptr);
   }

   /* get df */
   if (df_begin > 0 && df_end >= df_begin) {
      char *charptr = (char *) &(buffer[df_begin]);

      buffer[df_end] = '\0';
      if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_BIN, charptr) == 0) {
         message.df = CL_MIH_DF_BIN;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_AM, charptr) == 0) {
         message.df = CL_MIH_DF_AM;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_CCM, charptr) == 0) {
         message.df = CL_MIH_DF_CCM;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_CCRM, charptr) == 0) {
         message.df = CL_MIH_DF_CCRM;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_XML, charptr) == 0) {
         message.df = CL_MIH_DF_XML;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_SIM, charptr) == 0) {
         message.df = CL_MIH_DF_SIM;
      } else if (strcmp(CL_MIH_MESSAGE_DATA_FORMAT_SIRM, charptr) == 0) {
         message.df = CL_MIH_DF_SIRM;
      }
   }
   /* get mat */
   if (mat_begin > 0 && mat_end >= mat_begin) {
      char *charptr = (char *) &(buffer[mat_begin]);

      buffer[mat_end] = '\0';
      if (strcmp(CL_MIH_MESSAGE_ACK_TYPE_NAK, charptr) == 0) {
         message.mat = CL_MIH_MAT_NAK;
      } else if (strcmp(CL_MIH_MESSAGE_ACK_TYPE_ACK, charptr) == 0) {
         message.mat = CL_MIH_MAT_ACK;
      } else if (strcmp(CL_MIH_MESSAGE_ACK_TYPE_SYNC, charptr) == 0) {
         message.mat = CL_MIH_MAT_SYNC;
      }
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)message.mid);
   DPRINTF_LAYER(COMMD_LAYER, "dl: %d", (int)message.dl);
   DPRINTF_LAYER(COMMD_LAYER, "df: %s", cl_com_get_mih_df_string(message.df));
   DPRINTF_LAYER(COMMD_LAYER, "mat: %s", ocs::uti::or_null(cl_com_get_mih_mat_string(message.mat)));
   DPRINTF_LAYER(COMMD_LAYER, "tag: %d", (int)message.tag);
   DPRINTF_LAYER(COMMD_LAYER, "rid: %d", (int)message.rid);
#endif

   if (message.dl > CL_DEFINE_MAX_MESSAGE_LENGTH) {
      return CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR;
   }

   return CL_RETVAL_OK;
}

/** @brief Parse a MIH into a newly allocated message
 *
 * A bridge to ocs_xml_parse_mih() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_mih() returns
 */
int cl_xml_parse_MIH(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_MIH_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_MIH_t>();
   return ocs_xml_parse_mih(buffer, buffer_length, *message);
}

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
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

   /* get info */
   if (info_begin > 0 && info_end >= info_begin) {
      buffer[info_end] = '\0';
      std::string info;
      cl_com_transformXML2String((char *) &(buffer[info_begin]), &info);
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
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)message.mid);
   DPRINTF_LAYER(COMMD_LAYER, "starttime: %d", (int)message.starttime);
   DPRINTF_LAYER(COMMD_LAYER, "runtime: %d", (int)message.runtime);
   DPRINTF_LAYER(COMMD_LAYER, "brm: %d", (int)message.application_messages_brm);
   DPRINTF_LAYER(COMMD_LAYER, "bwm: %d", (int)message.application_messages_bwm);
   DPRINTF_LAYER(COMMD_LAYER, "noc: %d", (int)message.application_connections_noc);
   DPRINTF_LAYER(COMMD_LAYER, "status: %d", (int)message.application_status);
   DPRINTF_LAYER(COMMD_LAYER, "info: %s", ocs::uti::or_null(ocs_xml_text(message.info)));
#endif

   return CL_RETVAL_OK;
}

/** @brief Parse a SIRM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_sirm() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_sirm() returns
 */
int cl_xml_parse_SIRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_SIRM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_SIRM_t>();
   return ocs_xml_parse_sirm(buffer, buffer_length, *message);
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
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }


   /* get mid */
   if (mid_begin > 0 && mid_end >= mid_begin) {
      buffer[mid_end] = '\0';
      message.mid = cl_util_get_ulong_value((char *) &(buffer[mid_begin]));
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
   DPRINTF_LAYER(COMMD_LAYER, "mid: %d", (int)message.mid);
#endif

   return CL_RETVAL_OK;

}

/** @brief Parse an AM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_am() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_am() returns
 */
int cl_xml_parse_AM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_AM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_AM_t>();
   return ocs_xml_parse_am(buffer, buffer_length, *message);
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
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
#endif
   return CL_RETVAL_OK;
}

/** @brief Parse a CCM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_ccm() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_ccm() returns
 */
int cl_xml_parse_CCM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CCM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_CCM_t>();
   return ocs_xml_parse_ccm(buffer, buffer_length, *message);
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
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
#endif

   return CL_RETVAL_OK;
}

/** @brief Parse a CCRM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_ccrm() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_ccrm() returns
 */
int cl_xml_parse_CCRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CCRM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_CCRM_t>();
   return ocs_xml_parse_ccrm(buffer, buffer_length, *message);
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
                   cl_xml_parse_is_version((const char *) buffer, tag_begin, buffer_length)) {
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
      message.version = ocs_xml_parse_version((char *) &(buffer[version_begin]), buffer_length - version_begin);
   }

#if CL_DO_XML_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "version: %s", ocs::uti::or_null(ocs_xml_text(message.version)));
#endif
   return CL_RETVAL_OK;
}

/** @brief Parse a SIM into a newly allocated message
 *
 * A bridge to ocs_xml_parse_sim() for the callers that still own the message through a `std::unique_ptr`.
 *
 * @param buffer the received bytes
 * @param buffer_length how many
 * @param message must be empty; receives the parsed message, also when the parse fails after the parameter check,
 *        and is then possibly partly filled
 * @return #CL_RETVAL_PARAMS for no buffer or a set @p message, which is then left untouched, else what
 *         ocs_xml_parse_sim() returns
 */
int cl_xml_parse_SIM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_SIM_t> &message) {
   if (buffer == nullptr || message != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   message = std::make_unique<cl_com_SIM_t>();
   return ocs_xml_parse_sim(buffer, buffer_length, *message);
}

/**
 * @brief Escape the host and the component name of an endpoint for the attributes of a CM or CRM
 *
 * Both are escaped with cl_com_transformString2XML(), the counterpart of ocs_xml_parse_endpoint() (CS-3743).
 *
 * @param endpoint the endpoint
 * @param[out] host receives the escaped host name
 * @param[out] comp receives the escaped component name
 * @return #CL_RETVAL_OK, or the error of cl_com_transformString2XML()
 */
static int
ocs_xml_escape_endpoint(const cl_com_endpoint_t &endpoint, std::string &host, std::string &comp) {
   int ret_val = cl_com_transformString2XML(endpoint.comp_host.c_str(), &host);
   if (ret_val == CL_RETVAL_OK) {
      ret_val = cl_com_transformString2XML(endpoint.comp_name.c_str(), &comp);
   }
   return ret_val;
}

/**
 * @brief Write the GMSH and the CM of a client into a buffer
 *
 * The CM is sized from #CL_CONNECT_MESSAGE_SIZE plus the lengths of its values, the GMSH from
 * #CL_GMSH_MESSAGE_SIZE plus the length of that size. The GMSH is written at the start of the buffer, the CM at
 * offset `result.gmsh_size`; what is to be sent is `result.gmsh_size + result.message_size` bytes. Host and
 * component names are escaped with cl_com_transformString2XML() and counted with their escaped lengths (CS-3743);
 * a name without XML special characters is written as before. A data format, connection type or autoclose value
 * that is undefined is written as the empty string.
 *
 * @param buffer the write buffer of the connection
 * @param buffer_size its size
 * @param df the payload encoding the client asks for
 * @param ct stream or message oriented
 * @param ac whether the service may close the connection
 * @param dst the service the client connects to, written as `dst`
 * @param rdata the client itself, written as `rdata`
 * @param port the service port of the client
 * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() results
 * @return #CL_RETVAL_OK, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if both do not fit with a terminating NUL, or the error
 *         of cl_com_transformString2XML(); nothing is written then
 */
int ocs_xml_format_cm(unsigned char *buffer, const unsigned long buffer_size, const cl_xml_data_format_t df,
                      const cl_xml_connection_type_t ct, const cl_xml_connection_autoclose_t ac,
                      const cl_com_endpoint_t &dst, const cl_com_endpoint_t &rdata, const unsigned long port,
                      ocs_xml_format_result &result) {
   const char *format_type = "";
   const char *flow_type = "";
   const char *autoclose = "";

   result = ocs_xml_format_result{};

   std::string dst_host;
   std::string dst_comp;
   std::string rdata_host;
   std::string rdata_comp;
   int ret_val = ocs_xml_escape_endpoint(dst, dst_host, dst_comp);
   if (ret_val == CL_RETVAL_OK) {
      ret_val = ocs_xml_escape_endpoint(rdata, rdata_host, rdata_comp);
   }
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   unsigned long connect_message_size = CL_CONNECT_MESSAGE_SIZE;

   if (df == CL_CM_DF_BIN) {
      format_type = CL_CONNECT_MESSAGE_DATA_FORMAT_BIN;
   } else if (df == CL_CM_DF_XML) {
      format_type = CL_CONNECT_MESSAGE_DATA_FORMAT_XML;
   }
   connect_message_size = connect_message_size + strlen(format_type);

   if (ct == CL_CM_CT_STREAM) {
      flow_type = CL_CONNECT_MESSAGE_DATA_FLOW_STREAM;
   } else if (ct == CL_CM_CT_MESSAGE) {
      flow_type = CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE;
   }
   connect_message_size += strlen(flow_type);

   /* add port length and length of auto close */
   connect_message_size += cl_util_get_ulong_number_length(port);
   if (ac == CL_CM_AC_ENABLED) {
      autoclose = CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED;
   } else if (ac == CL_CM_AC_DISABLED) {
      autoclose = CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED;
   }
   connect_message_size += strlen(autoclose);

   connect_message_size += rdata_host.size();
   connect_message_size += rdata_comp.size();
   connect_message_size += cl_util_get_ulong_number_length(rdata.comp_id);

   connect_message_size += dst_host.size();
   connect_message_size += dst_comp.size();
   connect_message_size += cl_util_get_ulong_number_length(dst.comp_id);

   const unsigned long gmsh_message_size =
      CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_message_size);
   result.gmsh_size = gmsh_message_size;
   result.message_size = connect_message_size;

   if (buffer_size < (connect_message_size + gmsh_message_size + 1)) {
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }
   result.gmsh_written = snprintf(reinterpret_cast<char *>(buffer), buffer_size, CL_GMSH_MESSAGE,
                                  connect_message_size);
   result.message_written = snprintf(reinterpret_cast<char *>(&buffer[gmsh_message_size]),
                                     buffer_size - gmsh_message_size, CL_CONNECT_MESSAGE,
                                     CL_CONNECT_MESSAGE_VERSION,
                                     format_type,
                                     flow_type,
                                     dst_host.c_str(),
                                     dst_comp.c_str(),
                                     dst.comp_id,
                                     rdata_host.c_str(),
                                     rdata_comp.c_str(),
                                     rdata.comp_id,
                                     port,
                                     autoclose);
   return CL_RETVAL_OK;
}

/**
 * @brief Write the GMSH and the CRM of a service into a buffer
 *
 * The status text, the host and component name and the parameters are escaped with cl_com_transformString2XML()
 * (CS-3743, before only the parameters were, without checking the result); the condition is one of the constant
 * strings and written as it is. Text without XML special characters is written as before. The CRM is sized from
 * #CL_CONNECT_RESPONSE_MESSAGE_SIZE plus the escaped lengths of its values, the GMSH from #CL_GMSH_MESSAGE_SIZE plus
 * the length of that size. The GMSH is written at the start of the buffer, the CRM at offset `result.gmsh_size`;
 * what is to be sent is `result.gmsh_size + result.message_size` bytes.
 *
 * @param buffer the write buffer of the connection
 * @param buffer_size its size
 * @param connection_status the condition, e.g. #CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK
 * @param connection_status_text the text that goes with it
 * @param rdata the service itself, written as `rdata`
 * @param params the parameter list of the service, not yet escaped
 * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() results
 * @return #CL_RETVAL_OK, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if both do not fit with a terminating NUL, or the error
 *         of cl_com_transformString2XML(), e.g. #CL_RETVAL_PARAMS for no status text or no parameters; nothing is
 *         written then
 */
int ocs_xml_format_crm(unsigned char *buffer, const unsigned long buffer_size, const char *connection_status,
                       const char *connection_status_text, const cl_com_endpoint_t &rdata, const char *params,
                       ocs_xml_format_result &result) {
   result = ocs_xml_format_result{};

   std::string xml_status_text;
   std::string xml_host;
   std::string xml_comp;
   std::string xml_params;
   int ret_val = cl_com_transformString2XML(connection_status_text, &xml_status_text);
   if (ret_val == CL_RETVAL_OK) {
      ret_val = ocs_xml_escape_endpoint(rdata, xml_host, xml_comp);
   }
   if (ret_val == CL_RETVAL_OK) {
      ret_val = cl_com_transformString2XML(params, &xml_params);
   }
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   unsigned long connect_response_message_size = CL_CONNECT_RESPONSE_MESSAGE_SIZE;
   connect_response_message_size += strlen(connection_status);
   connect_response_message_size += xml_status_text.size();

   connect_response_message_size += xml_host.size();
   connect_response_message_size += xml_comp.size();
   connect_response_message_size += cl_util_get_ulong_number_length(rdata.comp_id);

   connect_response_message_size += xml_params.size();

   const unsigned long gmsh_message_size =
      CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_response_message_size);
   result.gmsh_size = gmsh_message_size;
   result.message_size = connect_response_message_size;

   if (buffer_size < (gmsh_message_size + connect_response_message_size + 1)) {
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }

   // the sizes were checked against buffer_size above, so nothing is cut
   result.gmsh_written = snprintf(reinterpret_cast<char *>(buffer), buffer_size, CL_GMSH_MESSAGE,
                                  connect_response_message_size);

   result.message_written = snprintf(reinterpret_cast<char *>(&buffer[gmsh_message_size]),
                                     buffer_size - gmsh_message_size, CL_CONNECT_RESPONSE_MESSAGE,
                                     CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                                     connection_status,
                                     xml_status_text.c_str(),
                                     xml_host.c_str(),
                                     xml_comp.c_str(),
                                     rdata.comp_id,
                                     xml_params.c_str());
   return CL_RETVAL_OK;
}

/**
 * @brief Size a MIH and write the GMSH announcing it into a buffer
 *
 * The first half of sending a message header: the GMSH goes out on its own, the MIH is written into the same
 * buffer by ocs_xml_format_mih() once the GMSH is sent, and then sent with its real length (`strlen()`), not with
 * the computed one. The MIH is sized from #CL_MIH_MESSAGE_SIZE plus the lengths of its values, the GMSH from
 * #CL_GMSH_MESSAGE_SIZE plus the length of that size.
 *
 * @param buffer the write buffer of the connection
 * @param buffer_size its size
 * @param mid the message id
 * @param dl the length of the payload
 * @param df the data format
 * @param mat the acknowledge type
 * @param tag the tag of the application
 * @param rid the id of the message this one answers
 * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() result of the GMSH;
 *             `message_written` stays -1
 * @return #CL_RETVAL_OK, or #CL_RETVAL_STREAM_BUFFER_OVERFLOW if the MIH or the GMSH does not fit with a
 *         terminating NUL; nothing is written then
 */
int ocs_xml_format_mih_gmsh(unsigned char *buffer, const unsigned long buffer_size, const unsigned long mid,
                            const unsigned long dl, const cl_xml_mih_data_format_t df, const cl_xml_ack_type_t mat,
                            const unsigned long tag, const unsigned long rid, ocs_xml_format_result &result) {
   result = ocs_xml_format_result{};
   unsigned long mih_message_size = CL_MIH_MESSAGE_SIZE;
   mih_message_size += cl_util_get_ulong_number_length(mid);
   mih_message_size += cl_util_get_ulong_number_length(dl);
   mih_message_size += strlen(cl_com_get_mih_df_string(df));
   mih_message_size += strlen(cl_com_get_mih_mat_string(mat));
   mih_message_size += cl_util_get_ulong_number_length(tag);
   mih_message_size += cl_util_get_ulong_number_length(rid);
   result.message_size = mih_message_size;

   if (buffer_size < (mih_message_size + 1)) {
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }

   const unsigned long gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(mih_message_size);
   result.gmsh_size = gmsh_message_size;
   if (buffer_size < (gmsh_message_size + 1)) {
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }
   result.gmsh_written = snprintf(reinterpret_cast<char *>(buffer), buffer_size, CL_GMSH_MESSAGE, mih_message_size);
   return CL_RETVAL_OK;
}

/**
 * @brief Write a MIH into a buffer
 *
 * The second half of sending a message header, see ocs_xml_format_mih_gmsh(). The caller sends `strlen()` of the
 * buffer, which is the returned length unless the buffer was too small.
 *
 * @param buffer the write buffer of the connection
 * @param buffer_size its size
 * @param mid the message id
 * @param dl the length of the payload
 * @param df the data format
 * @param mat the acknowledge type
 * @param tag the tag of the application
 * @param rid the id of the message this one answers
 * @return what snprintf() returned: the real length of the MIH
 */
int ocs_xml_format_mih(unsigned char *buffer, const unsigned long buffer_size, const unsigned long mid,
                       const unsigned long dl, const cl_xml_mih_data_format_t df, const cl_xml_ack_type_t mat,
                       const unsigned long tag, const unsigned long rid) {
   return snprintf(reinterpret_cast<char *>(buffer),
                   buffer_size,
                   CL_MIH_MESSAGE,
                   CL_MIH_MESSAGE_VERSION,
                   mid,
                   dl,
                   cl_com_get_mih_df_string(df),
                   cl_com_get_mih_mat_string(mat),
                   tag,
                   rid);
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
 * The info text is escaped with cl_com_transformString2XML(). Sized from #CL_SIRM_MESSAGE_SIZE plus the lengths of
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
 * @return #CL_RETVAL_OK, or the error of cl_com_transformString2XML() (#CL_RETVAL_PARAMS for no @p infotext)
 */
int ocs_xml_format_sirm(const unsigned long mid, const unsigned long starttime, const unsigned long runtime,
                        const unsigned long brm, const unsigned long bwm, const unsigned long noc,
                        const unsigned long status, const char *infotext, ocs::ByteBuffer &payload, int *written) {
   std::string xml_infotext;
   const int ret_val = cl_com_transformString2XML(infotext, &xml_infotext);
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
