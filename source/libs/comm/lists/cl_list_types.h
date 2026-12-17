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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Types shared by the commlib lists: the log levels, the application error entry and the application hooks
 *
 * The lists themselves are classes in namespace ocs::comm since CS-3262, each in its own header.
 */

#include <sys/time.h>
#include <pthread.h>

#include <cinttypes>
#include <string>
#include <vector>

struct cl_thread_settings_t;      ///< Forward declaration, see `cl_thread.h`
struct cl_thread_condition_t;    ///< Forward declaration, see `cl_thread.h`

/* THREAD_LIST: ocs::comm::ThreadList since CS-3262 step 8i, see ocs_ThreadList.h */


/***********************************************************************/

/** @brief The severity of an error the commlib reports to the application
 *
 * Kept from the commlib's own logging, which went into the debug trace of libuti with CS-3534.
 */
typedef enum cl_log_type {
   CL_LOG_OFF = 0,   ///< No severity
   CL_LOG_ERROR,     ///< An error
   CL_LOG_WARNING,   ///< A warning
   CL_LOG_INFO,      ///< An information
   CL_LOG_DEBUG      ///< A debug message
} cl_log_t;

/** @brief One error the commlib wants the application to know about
 *
 * The commlib cannot print to the application's log, so it queues errors here
 * and the application drains the list. `cl_already_logged` is what keeps a
 * connection that fails once a second from filling the log.
 */
struct cl_application_error_list_elem_t {
   int cl_error{0};                   ///< The commlib code, resolve with #cl_get_error_text
   std::string cl_info;               ///< Additional error information
   struct timeval cl_log_time{};      ///< When the message was added
   /// Set when this error was already logged within the last `CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT` seconds
   bool cl_already_logged{false};
   cl_log_t cl_err_type{CL_LOG_OFF};  ///< The level to report it at
};


/** @name The hooks an application hands to the commlib
 *
 * All optional. Each lets the application take over something the commlib
 * cannot do on its own, because it knows nothing about the application's log
 * file, its message tags or its state.
 * @{
 */
/// Report the application's state into `info_message`, answered to a `qping -info`
typedef unsigned long     (*cl_app_status_func_t)(std::string *info_message);
typedef void              (*cl_error_func_t)(const cl_application_error_list_elem_t *commlib_error);   ///< Take one queued commlib error
typedef const char *(*cl_tag_name_func_t)(unsigned long tag);   ///< Turn a numeric message tag into a name, for readable traces
/// Decide whether a connecting endpoint is admitted, answered in its connect response (CS-3522);
/// return false and fill `refusal_text` to refuse it for now with that reason ("service not ready")
typedef bool              (*cl_app_admission_func_t)(const char *comp_host, const char *comp_name,
                                                     unsigned long comp_id, std::string *refusal_text);
/** @} */


