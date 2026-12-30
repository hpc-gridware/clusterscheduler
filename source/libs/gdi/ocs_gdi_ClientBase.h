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
 *  Portions of this software are Copyright (c) 2025-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Setting up and tearing down a GDI client connection
 */

#include <string>
#include "uti/sge_component.h"

#include "comm/ocs_ApplicationTypes.h"
#include "tom/ocs_Types.h"

#include "gdi/ocs_gdi_ClientServerBase.h"
#include "sgeobj/sge_answer.h"

namespace ocs::gdi {
   /// Communication errors that are remembered until a caller asks for them
   enum sge_gdi_stored_com_error_t {
      SGE_COM_ACCESS_DENIED = 101,     ///< the peer refused the connection
      SGE_COM_ENDPOINT_NOT_UNIQUE,     ///< another component is already registered under this name
      SGE_COM_WAS_COMMUNICATION_ERROR  ///< some other communication error occurred
   };

   /// Standard GDI return values
   enum ErrorValue {
      AE_ERROR = -1,      ///< the call failed
      AE_OK = 0,          ///< the call succeeded
      AE_ALREADY_SETUP,   ///< the GDI was already set up for this thread
      AE_UNKNOWN_PARAM,   ///< an argument was not understood
      AE_QMASTER_DOWN     ///< qmaster could not be reached
   };

   /**
    * @brief Finding qmaster, connecting to it, and shutting the connection down
    *
    * Adds the client side to `ClientServerBase`: locating the active
    * qmaster through the `act_qmaster` file, registering with the commlib, and
    * remembering communication errors so a caller can ask about them later.
    */
   class ClientBase : public ClientServerBase {
      // required by commlib
      static void general_communication_error(const cl_application_error_list_elem_t *commlib_error);
   public:
      static bool sge_get_com_error_flag(uint32_t progid, sge_gdi_stored_com_error_t error_type, bool reset_error_flag);
      static bool connection_refused_not_ready(uint64_t connection_serial, std::string *reason);

      // find qmaster
      static int get_qm_name(char *master_host, const char *master_file, std::string &err_str);
      static int get_qm_name(char *master_host, const char *master_file);
      static int write_qm_name(const char *master_host, const char *master_file, std::string &err_str);
      static int write_qm_name(const char *master_host, const char *master_file);
      static const char *gdi_get_act_master_host(bool reread);
      static int gdi_is_alive(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, std::string *not_ready_reason = nullptr,
                              unsigned long *application_status = nullptr, std::string *info = nullptr);

      // connect to qmaster
      static int prepare_enroll(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      static ErrorValue setup(ProgName component_id, ThreadName thread_id, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                              bool is_qmaster_intern_client);
      static ErrorValue setup_and_enroll(ProgName component_id, ThreadName thread_id,
                                         ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                         const char *display_name = nullptr);
      static int shutdown();
   };
}
