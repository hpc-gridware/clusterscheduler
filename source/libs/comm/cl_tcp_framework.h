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
 * @brief The poll loop of the TCP transport
 *
 * Waits with `poll()` on the sockets of the connections of a handle, for
 * #CL_CT_TCP and #CL_CT_SSL_TLS alike. Connecting, listening, accepting,
 * reading and writing are members of ocs::comm::TcpConnection (CS-3748).
 */

#include "comm/cl_data_types.h"

int cl_com_tcp_open_connection_request_handler(cl_com_poll_t *poll_handle,
                                               cl_com_handle_t *handle,
                                               ocs::comm::ConnectionList &connection_list,
                                               cl_com_connection_t *service_connection,
                                               int timeout_val_sec,
                                               int timeout_val_usec,
                                               cl_select_method_t select_mode);
