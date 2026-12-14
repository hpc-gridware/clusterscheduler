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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this code are Copyright 2011 Univa Inc.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Interface of the client half of interactive job support
 */

#include <string>

#include "tom/ocs_Types.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "uti/ocs_Ternary.h"

#define COMM_SERVER "qrsh_ijs"      ///< commlib component name of this end; the client listens, so it is the server
#define COMM_CLIENT "shepherd_ijs"   ///< commlib component name of the shepherd, which connects back

void set_signal_handlers();
void* tty_to_commlib(void *t_conf);
void* commlib_to_tty(void *t_conf);

int start_ijs_server(cl_framework_t communication_framework,
                     const char *hostname, const char *username,
                     ocs::tom::ConstList<ocs::tom::RN> port_range,
                     COMM_HANDLE **phandle, std::string &err_msg);

int run_ijs_server(COMM_HANDLE *phandle, const char *remote_host,
   int nostdin, int noshell, int is_rsh, int is_qlogin,
   ocs::Ternary force_pty, ocs::Ternary suspend_remote, int *p_exit_status,
   std::string &err_msg, bool forward_x11 = false, char escape_char = '~');

int stop_ijs_server(COMM_HANDLE **phandle, std::string &err_msg);

void set_expected_reconnect_token(const char *token);

bool ijs_was_escape_disconnect();

int force_ijs_server_shutdown(COMM_HANDLE **phandle,
   const char *this_component, std::string &err_msg);

