#pragma once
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
 * @brief The two messages of the commlib's connect handshake: the CM a client opens a connection with, and the CRM
 *        the service answers it with (CS-3741, moved from cl_xml_parsing.h)
 *
 * Both are sent behind their own GMSH, without a MIH; their writers write the GMSH and the message in one go.
 * Free text is escaped with ocs::comm::XmlText::escape() and unescaped by the parsers: the host and component
 * names of both messages, the status text and the parameters of the CRM (CS-3743).
 */

#include <optional>
#include <string>

#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlTypes.h"

namespace ocs::comm {

   /**
    * @brief CM - Connect Message - a client announcing itself
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <cm version="CM_VERSION">
    *       <df>CM_DF</df>
    *       <ct>CM_CT</ct>
    *       <src host="CM_SRC_HOST" comp="CM_SRC_COMP" id="CM_SRC_ID"></src>
    *       <dst host="CM_DST_HOST" comp="CM_DST_COMP" id="CM_DST_ID"></dst>
    *       <rdata host="CM_RDATA_HOST" comp="CM_RDATA_COMP" id="CM_RDATA_ID"></rdata>
    *       <port>CM_PORT</port>
    *       <ac>CM_AC</ac>
    *    </cm>
    *
    *    CM_VERSION:     Version number of CM (e.g. "0.4")
    *    CM_DF:          "bin" or "xml" (connection Binary or XML data encoding)
    *    CM_CT:          "stream" or "message" (connection data flow control)
    *    CM_SRC_HOST:    Host name of source endpoint
    *    CM_SRC_COMP:    Component name of source endpoint
    *    CM_SRC_ID:      Component id of source endpoint
    *    CM_DST_HOST:    Host name of destination endpoint
    *    CM_DST_COMP:    Component name of destination endpoint
    *    CM_DST_ID:      Component id of destination endpoint
    *    CM_RDATA_HOST:  Host name of routing host endpoint
    *    CM_RDATA_COMP:  Component name of routing host endpoint
    *    CM_RDATA_ID:    Component id of routing host endpoint
    *    CM_PORT:        port where client is reachable (e.g. "0" not reachable, "5000" for port 5000 )
    *    CM_AC:          "enabled" or "disabled", used for auto close of connected clients when max. connection
    *                    count is reached at service component.
    * @endcode
    *
    * The writer does not write `src`. Filled by parse(); a field the message does not carry keeps its default, an
    * optional field is not set. Written by format(), which writes this side's protocol version, not `version`.
    */
   class ConnectMessage {
   public:
      std::optional<std::string> version;              ///< Protocol version the client speaks
      cl_xml_data_format_t df{CL_CM_DF_UNDEFINED};     ///< Payload encoding it asks for
      cl_xml_connection_type_t ct{CL_CM_CT_UNDEFINED}; ///< Stream or message oriented
      cl_xml_connection_autoclose_t ac{CL_CM_AC_UNDEFINED}; ///< Whether the service may close this connection
      unsigned long port{0};                           ///< The port the client itself listens on, if any
      /// Who the client thinks it is connecting to - need not be what the service calls itself
      std::optional<cl_com_endpoint_t> dst;
      std::optional<cl_com_endpoint_t> rdata;          ///< Who the client is

      /**
       * @brief Parse a client's connect message out of a buffer into this message
       *
       * Host and component names of `dst` and `rdata` are unescaped (CS-3743).
       *
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code, e.g.
       *         #CL_RETVAL_UNKNOWN for a message without port, version, data format, connection type, autoclose
       *         value, `dst` or `rdata`; the message is reset to its defaults first, a failed parse may leave it
       *         partly filled
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief Write the GMSH and this CM into a buffer
       *
       * The CM is sized from the length of its format string without parameters plus the lengths of its values, the
       * GMSH from GeneralHeader::MIN_SIZE plus the length of that size. The GMSH is written at the start of the
       * buffer, the CM at offset `result.gmsh_size`; what is to be sent is `result.gmsh_size + result.message_size`
       * bytes. Host and component names are escaped with XmlText::escape() and counted with their escaped lengths
       * (CS-3743). A data format, connection type or autoclose value that is undefined is written as the empty
       * string.
       *
       * @param buffer the write buffer of the connection
       * @param buffer_size its size
       * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() results
       * @return #CL_RETVAL_OK; #CL_RETVAL_PARAMS if `dst` or `rdata` is not set;
       *         #CL_RETVAL_STREAM_BUFFER_OVERFLOW if GMSH and CM do not fit with a terminating NUL; nothing is
       *         written then
       */
      [[nodiscard]] int format(unsigned char *buffer, unsigned long buffer_size, FormatResult &result) const;
   };

   /**
    * @brief CRM - Connect Response Message - admitted or refused
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <crm version="CRM_VERSION">
    *       <cs condition="CRM_CS_CONDITION">CRM_CS_TEXT</cs>
    *       <src host="CRM_SRC_HOST" comp="CRM_SRC_COMP" id="CRM_SRC_ID"></src>
    *       <dst host="CRM_DST_HOST" comp="CRM_DST_COMP" id="CRM_DST_ID"></dst>
    *       <rdata host="CRM_RDATA_HOST" comp="CRM_RDATA_COMP" id="CRM_RDATA_ID"></rdata>
    *       <params>CRM_QMASTER_PARAMS</params>
    *    </crm>
    *
    *    CRM_VERSION:        Version number of CRM (this side writes "0.3")
    *    CRM_CS_CONDITION:   Connection Status:
    *                           "connected"                -> No Errors
    *                           "access denied"            -> Service doesn't allow client to connect
    *                           "unsupported data format"  -> Message Format error
    *                           "endpoint not unique"      -> Client is already connected
    *                           "service not ready"        -> Service refuses for now, client may retry
    *    CRM_CS_TEXT:        User defined connection status error text
    *    CRM_SRC_HOST:       Host name of source endpoint
    *    CRM_SRC_COMP:       Component name of source endpoint
    *    CRM_SRC_ID:         Component id of source endpoint
    *    CRM_DST_HOST:       Host name of destination endpoint
    *    CRM_DST_COMP:       Component name of destination endpoint
    *    CRM_DST_ID:         Component id of destination endpoint
    *    CRM_RDATA_HOST:     Host name of routing host endpoint
    *    CRM_RDATA_COMP:     Component name of routing host endpoint
    *    CRM_RDATA_ID:       Component id of routing host endpoint
    *    CRM_QMASTER_PARAMS: Qmaster params eg: name=value:name=value:.....
    * @endcode
    *
    * The writer writes neither `src` nor `dst`. Filled by parse(); an optional field the message does not carry is
    * not set. Written by format(), which writes this side's protocol version, not `version`, and not `formats`. The
    * condition strings and the #cl_xml_connection_status_t values map onto each other through one table, used in
    * both directions.
    */
   class ConnectResponse {
   public:
      std::optional<std::string> version;                          ///< Protocol version the service speaks
      cl_xml_connection_status_t cs_condition{CL_CRM_CS_UNDEFINED}; ///< Admitted, or why not
      std::optional<std::string> cs_text;                          ///< The refusal in words, shown to the user
      /// Comma separated list of data formats the service accepts. @todo Not implemented - always "not supported"
      std::string formats;
      std::optional<cl_com_endpoint_t> rdata;                      ///< Who the service is
      std::optional<std::string> params;                           ///< Free-form parameters the service passes back

      /**
       * @brief Parse a service's connect answer out of a buffer into this message
       *
       * The status text, the host and component name of `rdata` and the parameters are unescaped (CS-3743); the
       * parameters are left as one `name=value:name=value` string for cl_com_connection_complete_request() to
       * split. An unknown condition leaves `cs_condition` at #CL_CRM_CS_UNDEFINED.
       *
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, else a `CL_RETVAL_*` code; the message
       *         is reset to its defaults first, a failed parse may leave it partly filled
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief Write the GMSH and this CRM into a buffer
       *
       * The condition is written as the string `cs_condition` maps to. The status text, the host and component
       * name of `rdata` and the parameters are escaped with XmlText::escape() (CS-3743). The CRM is sized from the
       * length of its format string without parameters plus the escaped lengths of its values, the GMSH from
       * GeneralHeader::MIN_SIZE plus the length of that size. The GMSH is written at the start of the buffer, the
       * CRM at offset `result.gmsh_size`; what is to be sent is `result.gmsh_size + result.message_size` bytes.
       *
       * @param buffer the write buffer of the connection
       * @param buffer_size its size
       * @param[out] result receives the computed sizes, also on an overflow, and the snprintf() results
       * @return #CL_RETVAL_OK; #CL_RETVAL_PARAMS if `cs_condition` is #CL_CRM_CS_UNDEFINED or out of range, or if
       *         `cs_text`, `rdata` or `params` is not set (an empty text is written as such);
       *         #CL_RETVAL_STREAM_BUFFER_OVERFLOW if GMSH and CRM do not fit with a terminating NUL; nothing is
       *         written then
       */
      [[nodiscard]] int format(unsigned char *buffer, unsigned long buffer_size, FormatResult &result) const;
   };

} // namespace ocs::comm
