#pragma once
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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The commlib's wire protocol: nine XML messages and their parsers
 *
 * Everything the two sides of a connection say to each other. Each message
 * appears three times in this file: as the format string that builds it, as
 * the struct a parser fills, and as the `cl_xml_parse_*` function that does
 * the filling.
 *
 * Reading order on the wire is always the same - a #CL_GMSH_MESSAGE giving
 * the byte length, then the message itself. That is why #cl_com_read_GMSH is
 * the first step of every read.
 *
 * @see @ref cl_communication.h, which drives these parsers
 */

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <arpa/inet.h>

#include "comm/ocs_Endpoint.h"
#include "uti/ocs_ByteBuffer.h"

#define CL_DEFINE_MAX_MESSAGE_LENGTH                 1024 * 1024 * 1024   ///< Largest message the commlib accepts, 1 GB - a longer one is refused rather than allocated



/** @name GMSH - Length prefix - every message is preceded by one
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <gmsh>
 *       <dl>GMSH_DL</dl>
 *    </gmsh>
 *
 *    GMSH_DL:     Data Length of the following XML struct in byte. (1 Byte = 8 bit)
 * @endcode
 * @{
 */
#define CL_GMSH_MESSAGE      "<gmsh><dl>%lu</dl></gmsh>"   ///< The GMSH as a format string
#define CL_GMSH_MESSAGE_SIZE 22   ///< Length of the GMSH format string without its parameters, for sizing the buffer
/** @} */

/** @name MIH - Message Information Header - what follows the prefix
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <mih version="MIH_VERSION">
 *       <mid>MIH_MID</mid>
 *       <dl>MIH_DL</dl>
 *       <df>MIH_DF</df>
 *       <mat>MIH_MAT</mat>
 *       <tag>MIH_TAG</tag>
 *       <rid>MIH_RID</rid>
 *    </mih>
 *
 *    MIH_VERSION: Version number of MIH (e.g. "0.4")
 *    MIH_MID:     Message ID (unsigned)
 *    MIH_DL:      Data Length of the following XML struct in byte
 *    MIH_DF:      Data Format of the following message:
 *                    "bin"  = binary message  "xml" (Binary or XML data encoding)
 *                    "xml"  = general xml message
 *                    "am"   = acknowledge message (AM)
 *                    "sim"  = status information message (SIM)
 *                    "sirm" = status information response message (SIRM)
 *                    "ccm"  = connection close message (CCM)
 *                    "ccrm" = connection close response message (CCRM)
 *    MIH_MAT:     Message Acknowledge Type:
 *                    "nak"  = not acknowledged
 *                    "ack"  = acknowledged after commlib has read the message
 *                    "sync" = acknowledged after application has read the message from NGC AND processed the message
 *    MIH_TAG:     User defined
 *    MIH_RID:     Response ID
 * @endcode
 * @{
 */
#define CL_MIH_MESSAGE          "<mih version=\"%s\"><mid>%lu</mid><dl>%lu</dl><df>%s</df><mat>%s</mat><tag>%lu</tag><rid>%lu</rid></mih>"   ///< The MIH as a format string
#define CL_MIH_MESSAGE_VERSION  "0.1"   ///< Protocol version this side writes into the MIH
#define CL_MIH_MESSAGE_SIZE     87   ///< Length of the MIH format string without its parameters, for sizing the buffer
#define CL_MIH_MESSAGE_ACK_TYPE_NAK     "nak"   ///< Acknowledge type `nak`: not acknowledged at all
#define CL_MIH_MESSAGE_ACK_TYPE_ACK     "ack"   ///< Acknowledge type `ack`: acknowledged once the commlib has read it
#define CL_MIH_MESSAGE_ACK_TYPE_SYNC    "sync"   ///< Acknowledge type `sync`: acknowledged only after the application took **and** processed it
#define CL_MIH_MESSAGE_DATA_FORMAT_BIN  "bin"   ///< Payload is binary
#define CL_MIH_MESSAGE_DATA_FORMAT_XML  "xml"   ///< Payload is XML
#define CL_MIH_MESSAGE_DATA_FORMAT_AM   "am"   ///< Not payload: this message is an AM
#define CL_MIH_MESSAGE_DATA_FORMAT_SIM  "sim"   ///< Not payload: this message is a SIM
#define CL_MIH_MESSAGE_DATA_FORMAT_SIRM "sirm"   ///< Not payload: this message is a SIRM
#define CL_MIH_MESSAGE_DATA_FORMAT_CCM  "ccm"   ///< Not payload: this message is a CCM
#define CL_MIH_MESSAGE_DATA_FORMAT_CCRM "ccrm"   ///< Not payload: this message is a CCRM
#define CL_MIH_MESSAGE_DATA_FORMAT_CM   "cm"   ///< Not payload: this message is a CM
#define CL_MIH_MESSAGE_DATA_FORMAT_CRM  "crm"   ///< Not payload: this message is a CRM
/** @} */

/** @name AM - Acknowledge Message
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <am version="AM_VERSION">
 *       <mid>AM_MID</mid>
 *    </am>
 *
 *    AM_VERSION: Version number of AM (e.g. "0.4")
 *    AM_MID:     Acknowledged message id
 * @endcode
 * @{
 */
#define CL_AM_MESSAGE       "<am version=\"%s\"><mid>%lu</mid></am>"   ///< The AM as a format string
#define CL_AM_MESSAGE_VERSION "0.1"   ///< Protocol version this side writes into the AM
#define CL_AM_MESSAGE_SIZE  34   ///< Length of the AM format string without its parameters, for sizing the buffer
/** @} */

/** @name CM - Connect Message - a client announcing itself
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
 * @{
 */
#define CL_CONNECT_MESSAGE         "<cm version=\"%s\"><df>%s</df><ct>%s</ct><dst host=\"%s\" comp=\"%s\" id=\"%lu\"></dst><rdata host=\"%s\" comp=\"%s\" id=\"%lu\"></rdata><port>%lu</port><ac>%s</ac></cm>"   ///< The CM as a format string
#define CL_CONNECT_MESSAGE_VERSION "0.4"   ///< Protocol version this side writes into the CM
#define CL_CONNECT_MESSAGE_SIZE   100 + 33   ///< Length of the CM format string without its parameters, for sizing the buffer
#define CL_CONNECT_MESSAGE_DATA_FORMAT_BIN    "bin"   ///< The client asks for binary payload
#define CL_CONNECT_MESSAGE_DATA_FORMAT_XML    "xml"   ///< The client asks for XML payload
#define CL_CONNECT_MESSAGE_DATA_FLOW_STREAM   "stream"   ///< The client asks for a stream oriented connection
#define CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE  "message"   ///< The client asks for a message oriented connection
#define CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED  "enabled"   ///< The client allows the service to close this connection to make room
#define CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED "disabled"   ///< The client does not allow that
/** @} */

/** @name CRM - Connect Response Message - admitted or refused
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
 *    CRM_VERSION:        Version number of CRM (e.g. "0.4")
 *    CRM_CS_CONDITION:   Connection Status:
 *                           "connected"                -> No Errors
 *                           "access denied"            -> Service doesn't allow client to connect
 *                           "unsupported data format"  -> Message Format error
 *                           "endpoint not unique"      -> Client is already connected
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
 * @{
 */
#define CL_CONNECT_RESPONSE_MESSAGE                              "<crm version=\"%s\"><cs condition=\"%s\">%s</cs><rdata host=\"%s\" comp=\"%s\" id=\"%lu\"></rdata><params>%s</params></crm>"   ///< The CRM as a format string
#define CL_CONNECT_RESPONSE_MESSAGE_VERSION                      "0.3"   ///< Protocol version this side writes into the CRM
#define CL_CONNECT_RESPONSE_MESSAGE_SIZE                         101   ///< Length of the CRM format string without its parameters, for sizing the buffer
#define CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK         "connected"   ///< The service admits the client
#define CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED     "access denied"   ///< Refused, see #CL_CRM_CS_DENIED
#define CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_UNIQUE "endpoint not unique"   ///< Refused: a component of that name and id is already connected
#define CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_UNSUP_DATA_FORMAT "unsupported data format"   ///< Refused: the service does not speak the data format the client asked for
#define CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_READY  "service not ready"   ///< Refused for now, see #CL_CRM_CS_NOT_READY
/** @} */

/** @name SIM - Status Information Message - what `qping` sends
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <sim version="SIM_VERSION">
 *    </sim>
 *
 *    SIM_VERSION: version number of SIM (e.g. "0.4")
 * @endcode
 * @{
 */
#define CL_SIM_MESSAGE               "<sim version=\"%s\"></sim>"   ///< The SIM as a format string
#define CL_SIM_MESSAGE_VERSION       "0.1"   ///< Protocol version this side writes into the SIM
#define CL_SIM_MESSAGE_SIZE          25   ///< Length of the SIM format string without its parameters, for sizing the buffer
/** @} */

/** @name SIRM - Status Information Response Message
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <sirm version="SIRM_VERSION">
 *       <mid>SIRM_MID/mid>
 *       <starttime>SIRM_STARTTIME</starttime>
 *       <runtime>SIRM_RUNTIME</runtime>
 *       <application>
 *          <messages>
 *             <brm>SIRM_APPLICATION_MESSAGES_BRM</brm>
 *             <bwm>SIRM_APPLICATION_MESSAGES_BWM</bwm>
 *          </messages>
 *          <connections>
 *             <noc>SIRM_APPLICATION_CONNECTIONS_NOC</noc>
 *          </connections>
 *          <status>SIRM_APPLICATION_STATUS</status>
 *       </application>
 *       <info>SIRM_INFO</info>
 *    </sirm>
 *
 *    SIRM_VERSION:                       Version number of CCM (e.g. "0.4")
 *    SIRM_MID:                           Message Id of SIRM
 *    SIRM_STARTTIME:                     (unsigned Integer) Starttime of service (Unix timestamp)
 *    SIRM_RUNTIME:                       (unsigned Integer) Runtime since starttime (in seconds)
 *    SIRM_APPLICATION_MESSAGES_BRM:      Buffered read messages for application (service)
 *    SIRM_APPLICATION_MESSAGES_BWM:      Buffered write messages from application (service)
 *    SIRM_APPLICATION_CONNECTIONS_NOC:   No. of connected clients
 *    SIRM_APPLICATION_STATUS:            (Unsigned Integer) Application status
 *    SIRM_INFO:                          Application status information string
 * @endcode
 * @{
 */
#define CL_SIRM_MESSAGE            "<sirm version=\"%s\"><mid>%lu</mid><starttime>%lu</starttime><runtime>%lu</runtime><application><messages><brm>%lu</brm><bwm>%lu</bwm></messages><connections><noc>%lu</noc></connections><status>%lu</status></application><info>%s</info></sirm>"   ///< The SIRM as a format string
#define CL_SIRM_MESSAGE_VERSION    "0.1"   ///< Protocol version this side writes into the SIRM
#define CL_SIRM_MESSAGE_SIZE       218   ///< Length of the SIRM format string without its parameters, for sizing the buffer
/** @} */

/** @name CCM - Connection Close Message
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <ccm version="CCM_VERSION"></ccm>
 *
 *    CCM_VERSION: version number of CCM (e.g. "0.4")
 * @endcode
 * @{
 */
#define CL_CCM_MESSAGE                              "<ccm version=\"%s\"></ccm>"   ///< The CCM as a format string
#define CL_CCM_MESSAGE_VERSION                      "0.1"   ///< Protocol version this side writes into the CCM
#define CL_CCM_MESSAGE_SIZE                         25   ///< Length of the CCM format string without its parameters, for sizing the buffer
/** @} */

/** @name CCRM - Connection Close Response Message
 *
 * The XML it is sent as, and what each placeholder stands for:
 *
 * @code
 *    <ccrm version="CCRM_VERSION"></ccrm>
 *
 *    CCRM_VERSION: version number of CCRM (e.g. "0.4")
 * @endcode
 * @{
 */
#define CL_CCRM_MESSAGE                              "<ccrm version=\"%s\"></ccrm>"   ///< The CCRM as a format string
#define CL_CCRM_MESSAGE_VERSION                      "0.1"   ///< Protocol version this side writes into the CCRM
#define CL_CCRM_MESSAGE_SIZE                         27   ///< Length of the CCRM format string without its parameters, for sizing the buffer
/** @} */



/** @brief Payload encoding a client asks for in its CM */
typedef enum cl_xml_data_format_def {
   CL_CM_DF_UNDEFINED = 1,   ///< Unset
   CL_CM_DF_BIN,             ///< Binary
   CL_CM_DF_XML              ///< XML
} cl_xml_data_format_t;
/** @brief What follows a MIH
 *
 * Two things at once, which is worth noticing: the first values say how the
 * application's payload is encoded, the rest say that there is no application
 * payload at all and the message is one of the protocol's own. That is how a
 * reader knows whether to hand the message up or handle it itself.
 */
typedef enum cl_xml_mih_data_format_def {
   CL_MIH_DF_UNDEFINED = 1,   ///< Unset
   CL_MIH_DF_BIN,             ///< Application payload, binary
   CL_MIH_DF_XML,             ///< Application payload, XML
   CL_MIH_DF_AM,              ///< Protocol message: acknowledgement
   CL_MIH_DF_SIM,             ///< Protocol message: status request
   CL_MIH_DF_SIRM,            ///< Protocol message: status answer
   CL_MIH_DF_CCM,             ///< Protocol message: close request
   CL_MIH_DF_CCRM,            ///< Protocol message: close answer
   CL_MIH_DF_CM,              ///< Protocol message: connect request
   CL_MIH_DF_CRM              ///< Protocol message: connect answer
} cl_xml_mih_data_format_t;

/** @brief What an acknowledgement promises the sender
 *
 * The difference between the last two is the whole point: #CL_MIH_MAT_ACK
 * says the bytes arrived, #CL_MIH_MAT_SYNC says the application acted on
 * them.
 */
typedef enum cl_xml_ack_type_def {
   CL_MIH_MAT_UNDEFINED = 1,   ///< Unset
   CL_MIH_MAT_NAK,             ///< No acknowledgement is sent
   CL_MIH_MAT_ACK,             ///< Acknowledged when the commlib has read it
   CL_MIH_MAT_SYNC             ///< Acknowledged only after the application took **and** processed it
} cl_xml_ack_type_t;

/** @brief Whether a connection carries a byte stream or discrete messages */
typedef enum cl_xml_connection_type_def {
   CL_CM_CT_UNDEFINED = 1,   ///< Unset
   CL_CM_CT_STREAM,          ///< A byte stream
   CL_CM_CT_MESSAGE          ///< Discrete messages
} cl_xml_connection_type_t;

/** @brief Whether a service may close this connection to make room
 *
 * A client says so in its CM. It is what lets a service at its connection
 * limit drop the clients that can stand it instead of refusing everyone -
 * see #CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS.
 */
typedef enum cl_xml_connection_autoclose_def {
   CL_CM_AC_UNDEFINED = 1,   ///< Unset
   CL_CM_AC_ENABLED,         ///< The service may close it
   CL_CM_AC_DISABLED         ///< It may not
} cl_xml_connection_autoclose_t;

/** @brief What a service answers in its CRM
 *
 * Everything but #CL_CRM_CS_CONNECTED is a refusal, and the reason is what
 * the rejected client is told - which is why they are distinguished rather
 * than collapsed into one "no".
 */
typedef enum cl_xml_connection_status_def {
   CL_CRM_CS_UNDEFINED = 1,        ///< Unset
   CL_CRM_CS_CONNECTED,            ///< Admitted
   CL_CRM_CS_DENIED,               ///< Refused: host name check failed, or the port or debug client rules not met
   CL_CRM_CS_ENDPOINT_NOT_UNIQUE,  ///< Refused: a component of that name and id is already connected
   CL_CRM_CS_UNSUPPORTED,          ///< Refused: the data format asked for is not supported
   CL_CRM_CS_NOT_READY             ///< Refused for now: the service is not ready yet, the client may retry (CS-3522)
} cl_xml_connection_status_t;


/* XML data types */
/** @brief A parsed GMSH - the length prefix */
struct cl_com_GMSH_t {
   unsigned long dl;   ///< Byte length of the message that follows
};

/** @brief A parsed CM - what a client says when it connects
 *
 * Filled by ocs_xml_parse_cm() into a value of the caller, or made by cl_xml_parse_CM() and owned by the caller's
 * `std::unique_ptr`. A field the message does not carry keeps its default; an optional field is not set.
 */
struct cl_com_CM_t {
   std::optional<std::string> version;              ///< Protocol version the client speaks
   cl_xml_data_format_t df{CL_CM_DF_UNDEFINED};     ///< Payload encoding it asks for
   cl_xml_connection_type_t ct{CL_CM_CT_UNDEFINED}; ///< Stream or message oriented
   cl_xml_connection_autoclose_t ac{CL_CM_AC_UNDEFINED}; ///< Whether the service may close this connection
   unsigned long port{0};                           ///< The port the client itself listens on, if any
   /// Who the client thinks it is connecting to - need not be what the service calls itself
   std::optional<cl_com_endpoint_t> dst;
   std::optional<cl_com_endpoint_t> rdata;          ///< Who the client is
};

/** @brief A parsed CRM - the service's answer to a CM
 *
 * Filled by ocs_xml_parse_crm() into a value of the caller, or made by cl_xml_parse_CRM() and owned by the caller's
 * `std::unique_ptr`. An optional field the message does not carry is not set.
 */
struct cl_com_CRM_t {
   std::optional<std::string> version;                          ///< Protocol version the service speaks
   cl_xml_connection_status_t cs_condition{CL_CRM_CS_UNDEFINED}; ///< Admitted, or why not
   std::optional<std::string> cs_text;                          ///< The refusal in words, shown to the user
   /// Comma separated list of data formats the service accepts. @todo Not implemented - always "not supported"
   std::string formats;
   std::optional<cl_com_endpoint_t> rdata;                      ///< Who the service is
   std::optional<std::string> params;                           ///< Free-form parameters the service passes back
};

/** @brief A parsed MIH - the header of every message
 *
 * Filled by ocs_xml_parse_mih() into a value of the caller, or made by cl_xml_parse_MIH() and owned by the caller's
 * `std::unique_ptr`. A field the header does not carry keeps its default.
 */
struct cl_com_MIH_t {
   std::optional<std::string> version;          ///< Protocol version
   unsigned long mid{0};                        ///< Message id
   unsigned long dl{0};                         ///< Byte length of the payload
   cl_xml_mih_data_format_t df{CL_MIH_DF_UNDEFINED}; ///< Whether payload follows, and in what form
   cl_xml_ack_type_t mat{CL_MIH_MAT_UNDEFINED}; ///< What acknowledgement the sender wants
   unsigned long tag{0};                        ///< The application's own tag, passed through untouched
   unsigned long rid{0};                        ///< The message id this one answers, or 0
};

/** @brief A parsed AM - an acknowledgement
 *
 * Filled by ocs_xml_parse_am() into a value of the caller, or made by cl_xml_parse_AM() and owned by the
 * caller's `std::unique_ptr`.
 */
struct cl_com_AM_t {
   std::optional<std::string> version;   ///< Protocol version, not set if the message carries none
   unsigned long mid{0};                 ///< The message being acknowledged, 0 if the message names none
};

/** @brief A parsed SIM - a status request, carrying nothing but its version
 *
 * Filled by ocs_xml_parse_sim() into a value of the caller, or made by cl_xml_parse_SIM() and owned by the
 * caller's `std::unique_ptr`.
 */
struct cl_com_SIM_t {
   std::optional<std::string> version;   ///< Protocol version, not set if the message carries none
};

/** @brief A parsed SIRM - what `qping` prints
 *
 * The counters come from the answering side's #cl_com_handle_statistic_t. Filled by ocs_xml_parse_sirm() into a
 * value of the caller, or made by cl_xml_parse_SIRM() and owned by a `std::unique_ptr`: the message it answers holds
 * it, cl_commlib_get_endpoint_status() hands it to the caller.
 * A counter the message does not carry is 0.
 */
struct cl_com_SIRM_t {
   std::optional<std::string> version;              ///< Protocol version, not set if the message carries none
   unsigned long mid{0};                            ///< The SIM being answered
   unsigned long starttime{0};                      ///< When the answering component started
   unsigned long runtime{0};                        ///< How long it has been running
   /// Buffered read messages: received and waiting for the application
   unsigned long application_messages_brm{0};
   unsigned long application_messages_bwm{0};       ///< Buffered write messages: queued and not yet sent
   unsigned long application_connections_noc{0};    ///< Number of open connections
   unsigned long application_status{0};             ///< Whatever the application's #cl_app_status_func_t returned
   std::optional<std::string> info;                 ///< The text that came with it, not set if there is none
};

/** @brief A parsed CCM - a request to close, carrying nothing but its version
 *
 * Filled by ocs_xml_parse_ccm() into a value of the caller, or made by cl_xml_parse_CCM() and owned by the
 * caller's `std::unique_ptr`.
 */
struct cl_com_CCM_t {
   std::optional<std::string> version;   ///< Protocol version, not set if the message carries none
};

/** @brief A parsed CCRM - the answer confirming a close
 *
 * Filled by ocs_xml_parse_ccrm() into a value of the caller, or made by cl_xml_parse_CCRM() and owned by the
 * caller's `std::unique_ptr`.
 */
struct cl_com_CCRM_t {
   std::optional<std::string> version;   ///< Protocol version, not set if the message carries none
};


const char *cl_com_get_mih_df_string(cl_xml_mih_data_format_t df);

const char *cl_com_get_mih_mat_string(cl_xml_ack_type_t mat);




/* xml parsing functions */
int cl_xml_parse_GMSH(unsigned char *buffer, unsigned long buffer_length, cl_com_GMSH_t *header,
                      unsigned long *used_buffer_length);

int ocs_xml_parse_cm(unsigned char *buffer, unsigned long buffer_length, cl_com_CM_t &message);

int cl_xml_parse_CM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CM_t> &message);

int ocs_xml_parse_crm(unsigned char *buffer, unsigned long buffer_length, cl_com_CRM_t &message);

int cl_xml_parse_CRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CRM_t> &message);

int ocs_xml_parse_mih(unsigned char *buffer, unsigned long buffer_length, cl_com_MIH_t &message);

int cl_xml_parse_MIH(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_MIH_t> &message);

int ocs_xml_parse_am(unsigned char *buffer, unsigned long buffer_length, cl_com_AM_t &message);

int cl_xml_parse_AM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_AM_t> &message);

int ocs_xml_parse_sim(unsigned char *buffer, unsigned long buffer_length, cl_com_SIM_t &message);

int cl_xml_parse_SIM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_SIM_t> &message);

int ocs_xml_parse_sirm(unsigned char *buffer, unsigned long buffer_length, cl_com_SIRM_t &message);

int cl_xml_parse_SIRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_SIRM_t> &message);

int ocs_xml_parse_ccm(unsigned char *buffer, unsigned long buffer_length, cl_com_CCM_t &message);

int cl_xml_parse_CCM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CCM_t> &message);

int ocs_xml_parse_ccrm(unsigned char *buffer, unsigned long buffer_length, cl_com_CCRM_t &message);

int cl_xml_parse_CCRM(unsigned char *buffer, unsigned long buffer_length, std::unique_ptr<cl_com_CCRM_t> &message);

int cl_com_transformString2XML(const char *input, std::string *output);

int cl_com_transformXML2String(const char *input, std::string *output);


/** @name Writers - the control messages as the commlib puts them on the wire
 *
 * Every writer sizes its message by hand, from the `*_SIZE` constant of the message plus the lengths of the
 * values, and then formats it with the format string of the message. The computed size is what the GMSH announces
 * and what is sent; the writers expose it next to what snprintf() really wrote, so that a test can compare the two
 * (CS-3741). They do not check that the two agree.
 *
 * Free text is escaped with cl_com_transformString2XML() and unescaped by the parsers: the host and component names
 * of a CM and a CRM, the status text and the parameters of a CRM (CS-3743) and the info text of a SIRM.
 * @{
 */

/** @brief What a writer of a GMSH and its message computed, and what it wrote */
struct ocs_xml_format_result {
   unsigned long gmsh_size{0};    ///< Length of the GMSH as computed; the message is written at this offset
   unsigned long message_size{0}; ///< Length of the message as computed - the `dl` written into the GMSH
   int gmsh_written{-1};          ///< What snprintf() returned for the GMSH, its real length; -1: not written
   int message_written{-1};       ///< What snprintf() returned for the message, its real length; -1: not written
};

int ocs_xml_format_cm(unsigned char *buffer, unsigned long buffer_size, cl_xml_data_format_t df,
                      cl_xml_connection_type_t ct, cl_xml_connection_autoclose_t ac, const cl_com_endpoint_t &dst,
                      const cl_com_endpoint_t &rdata, unsigned long port, ocs_xml_format_result &result);

int ocs_xml_format_crm(unsigned char *buffer, unsigned long buffer_size, const char *connection_status,
                       const char *connection_status_text, const cl_com_endpoint_t &rdata, const char *params,
                       ocs_xml_format_result &result);

int ocs_xml_format_mih_gmsh(unsigned char *buffer, unsigned long buffer_size, unsigned long mid, unsigned long dl,
                            cl_xml_mih_data_format_t df, cl_xml_ack_type_t mat, unsigned long tag, unsigned long rid,
                            ocs_xml_format_result &result);

int ocs_xml_format_mih(unsigned char *buffer, unsigned long buffer_size, unsigned long mid, unsigned long dl,
                       cl_xml_mih_data_format_t df, cl_xml_ack_type_t mat, unsigned long tag, unsigned long rid);

ocs::ByteBuffer ocs_xml_format_am(unsigned long mid, int *written = nullptr);

ocs::ByteBuffer ocs_xml_format_sim(int *written = nullptr);

ocs::ByteBuffer ocs_xml_format_ccm(int *written = nullptr);

ocs::ByteBuffer ocs_xml_format_ccrm(int *written = nullptr);

int ocs_xml_format_sirm(unsigned long mid, unsigned long starttime, unsigned long runtime, unsigned long brm,
                        unsigned long bwm, unsigned long noc, unsigned long status, const char *infotext,
                        ocs::ByteBuffer &payload, int *written = nullptr);

/** @} */
