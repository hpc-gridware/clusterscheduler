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
 * @brief The value types of the commlib wire protocol: the enums of the control messages and the message size limit
 *        (CS-3741, moved from cl_xml_parsing.h)
 *
 * The enums are public commlib API, used by `qping`, IJS and the gdi; they keep their names until the API layer is
 * renamed.
 */

namespace ocs::comm {

   /** @brief Largest message the commlib accepts, 1 GB - a longer one is refused rather than allocated */
   constexpr unsigned long MAX_MESSAGE_LENGTH = 1024UL * 1024 * 1024;

} // namespace ocs::comm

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

namespace ocs::comm {

   /**
    * @brief The `df` string a #cl_xml_mih_data_format_t is written as in a MIH
    * @param df the value
    * @return the string that goes into the MIH, e.g. `"bin"`; `"undefined"` for #CL_MIH_DF_UNDEFINED and for a
    *         value out of range
    */
   [[nodiscard]] const char *mih_data_format_name(cl_xml_mih_data_format_t df);

   /**
    * @brief The `mat` string a #cl_xml_ack_type_t is written as in a MIH
    * @param mat the value
    * @return the string that goes into the MIH, e.g. `"ack"`; `"undefined"` for #CL_MIH_MAT_UNDEFINED and for a
    *         value out of range
    */
   [[nodiscard]] const char *ack_type_name(cl_xml_ack_type_t mat);

} // namespace ocs::comm
