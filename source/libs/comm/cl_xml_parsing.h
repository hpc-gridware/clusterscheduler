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
 * @brief The commlib's wire protocol: the control messages and their parsers
 *
 * Everything the two sides of a connection say to each other. Each message
 * appears three times in this file: as the format string that builds it, as
 * the struct a parser fills, and as the `ocs_xml_parse_*` function that does
 * the filling. The GMSH and the MIH, the two headers in front of every
 * message, are ocs::comm::GeneralHeader and ocs::comm::MessageInfoHeader in
 * ocs_MessageHeader.h, the CM and the CRM of the connect handshake are
 * ocs::comm::ConnectMessage and ocs::comm::ConnectResponse in
 * ocs_ConnectMessage.h, the AM is ocs::comm::AckMessage in ocs_AckMessage.h,
 * the CCM and the CCRM of the close handshake are ocs::comm::CloseRequest and
 * ocs::comm::CloseResponse in ocs_CloseMessage.h, and the SIM is
 * ocs::comm::StatusInfoRequest in ocs_StatusMessage.h (CS-3741). What is left
 * here is the SIRM.
 *
 * Reading order on the wire is always the same - a GMSH giving the byte
 * length, then the message itself. That is why cl_com_read_GMSH() is the
 * first step of every read.
 *
 * @see @ref cl_communication.h, which drives these parsers
 */

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include <arpa/inet.h>

#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"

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


/* XML data types */
/** @brief A parsed SIRM - what `qping` prints
 *
 * The counters come from the answering side's #cl_com_handle_statistic_t. Filled by ocs_xml_parse_sirm() into a
 * value of the caller; the receiving commlib parses it into one owned by a `std::unique_ptr` of the SIM message it
 * answers (cl_com_message_t::message_sirm), and cl_commlib_get_endpoint_status() hands that to the caller.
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


/* xml parsing functions */
int ocs_xml_parse_sirm(unsigned char *buffer, unsigned long buffer_length, cl_com_SIRM_t &message);


/** @name Writers - the control messages as the commlib puts them on the wire
 *
 * Every writer sizes its message by hand, from the `*_SIZE` constant of the message plus the lengths of the
 * values, and then formats it with the format string of the message. The computed size is what the GMSH announces
 * and what is sent; the writers expose it next to what snprintf() really wrote, so that a test can compare the two
 * (CS-3741). They do not check that the two agree.
 *
 * Free text is escaped with ocs::comm::XmlText::escape() and unescaped by the parsers: here the info text of a
 * SIRM; the free text of the CM and the CRM is escaped the same way (CS-3743).
 * @{
 */

int ocs_xml_format_sirm(unsigned long mid, unsigned long starttime, unsigned long runtime, unsigned long brm,
                        unsigned long bwm, unsigned long noc, unsigned long status, const char *infotext,
                        ocs::ByteBuffer &payload, int *written = nullptr);

/** @} */
