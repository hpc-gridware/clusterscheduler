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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations, qualities and status codes of the answer list
 *
 * @see sge_answer.cc
 */

#include <string>

#include "uti/sge_dstring.h"
#include "sgeobj/tom/ocs_tom_MA.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

/// How severe an answer element is; also selects the stream and macro it is printed with
typedef enum {
   ANSWER_QUALITY_CRITICAL = 0, ///< the operation failed and the component cannot continue
   ANSWER_QUALITY_ERROR = 1,    ///< the operation failed
   ANSWER_QUALITY_WARNING = 2,  ///< the operation succeeded, but not as asked for
   ANSWER_QUALITY_INFO = 3,     ///< the operation succeeded; purely informational
   ANSWER_QUALITY_END = 4       ///< not a quality; needs to be the last element
} answer_quality_t;

/**
 * @brief Valid values for `AN_status`
 *
 * The status is what a client turns into its exit code, so these values are
 * part of the interface and must not be renumbered.
 */
typedef enum {
   STATUS_OK = 1,            ///< everything was fine
   STATUS_ESEMANTIC,         ///< semantic error
   STATUS_EEXIST,            ///< elem does not exist OR it exists for an "add" request
   STATUS_EUNKNOWN,          ///< unknown error occurred
   STATUS_ENOIMP,            ///< command not implemented for target
   STATUS_ENOKEY,            ///< missing key field in case of add, del, mod
   STATUS_ESYNTAX,           ///< syntax error parsing a_source field
   STATUS_EDENIED2HOST,      ///< operation denied to this host
   STATUS_ENOMGR,            ///< operation needs manager privileges
   STATUS_ENOOPR,            ///< operation needs operator privileges
   STATUS_NOQMASTER,         ///< failed to reach sge_qmaster
   STATUS_NOCOMMD,           ///< failed to reach commd
   STATUS_NOCONFIG,          ///< missing dir/conf (cell, common, bootstrap)
   STATUS_EDISK,             ///< disk operation failed
   STATUS_ENOSUCHUSER,       ///< can't resolve user
   STATUS_NOSUCHGROUP,       ///< can't resolve group
   STATUS_EMALLOC,           ///< can't allocate memory
   STATUS_ENOTOWNER,         ///< need to be owner for this operation
   STATUS_ESUBHLIC,          ///< too few submit host licenses
   STATUS_DENIED,            ///< not allowed to do whatever you try
   STATUS_EVERSION,          ///< qmaster GDI version differs from clients GDI version
   STATUS_ELIMIT,            ///< limit exceeded
   STATUS_ERROR1,            ///< general error 1
   STATUS_ERROR2,            ///< general error 2
   STATUS_ERROR3,            ///< general error 3
   STATUS_OK_DOAGAIN,        ///< everything was fine but the transaction has to be repeated
   STATUS_NOTOK_DOAGAIN,     ///< transaction was rejected, try again later (used as qsub's exit code)
   STATUS_ENOTAVAILABLE      ///< requested feature not available in this product version
} an_status_t;


bool answer_has_quality(const ocs::tom::ConstElement<ocs::tom::AN> answer, answer_quality_t quality);

bool answer_is_recoverable(const ocs::tom::ConstElement<ocs::tom::AN> answer);

void answer_exit_if_not_recoverable(const ocs::tom::ConstElement<ocs::tom::AN> answer);

const char *answer_get_quality_text(const ocs::tom::ConstElement<ocs::tom::AN> answer);

uint32_t answer_get_status(const ocs::tom::ConstElement<ocs::tom::AN> answer);

void answer_print_text(const ocs::tom::ConstElement<ocs::tom::AN> answer, 
                       FILE *stream,
                       const char *prefix,
                       const char *suffix);

std::string &ocs_answer_text_append(std::string &out, ocs::tom::ConstElement<ocs::tom::AN> answer);

std::string &ocs_answer_list_text_append(std::string &out, ocs::tom::ConstList<ocs::tom::AN> alp);

// bridges for libs/japi, whose diagnosis buffers are still dstrings (CS-3463, deferred)
void answer_to_dstring(ocs::tom::ConstElement<ocs::tom::AN> answer, dstring *diag);
void answer_list_to_dstring(ocs::tom::ConstList<ocs::tom::AN> alp, dstring *diag);

bool answer_list_add_sprintf(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint32_t status,
                             answer_quality_t quality, const char *fmt, ...);

bool answer_list_has_quality(const ocs::tom::ListPtr<ocs::tom::AN> *answer_list, 
                             answer_quality_t quality);

void answer_list_remove_quality(const ocs::tom::List<ocs::tom::AN> answer_list, answer_quality_t quality);


bool answer_list_has_status(const ocs::tom::ListPtr<ocs::tom::AN> *answer_list, 
                            uint32_t status);

bool answer_list_has_error(const ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

void answer_list_on_error_print_or_exit(const ocs::tom::ListPtr<ocs::tom::AN> *answer_list, FILE *stream);

int answer_list_print_err_warn(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                               const char *critical_prefix,
                               const char *err_prefix,
                               const char *warn_prefix);

bool answer_list_output(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

bool answer_list_log(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bool is_free_list, bool show_info);

int answer_list_handle_request_answer_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, FILE *stream);

bool answer_list_add(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *text,
                     uint32_t status, answer_quality_t quality);

bool answer_list_add_elem(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ElementPtr<ocs::tom::AN> &&answer);

void answer_list_replace(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ListPtr<ocs::tom::AN> *new_list);

void answer_list_append_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ListPtr<ocs::tom::AN> *new_list);

int show_answer(const ocs::tom::ConstList<ocs::tom::AN> alp);

int show_answer_list(const ocs::tom::ConstList<ocs::tom::AN> alp);

