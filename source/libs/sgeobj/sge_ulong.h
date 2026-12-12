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
 * @brief Declarations for parsing and printing numeric values
 *
 * @see sge_ulong.cc
 */

#include <string>
#include <utility>

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_ULNG.h"


#include "sgeobj/ocs_CEntry.h"
#include "sgeobj/sge_answer.h"

bool
ocs_double_infinity_append(std::string &out, double value);

std::string &
ocs_double_time_append(std::string &out, double value, bool with_microseconds = false);
std::string
ocs_double_time(double value, bool with_microseconds = false);

std::string &
ocs_double_memory_append(std::string &out, double value);
std::string
ocs_double_memory(double value);

bool
ocs_double_int_append(std::string &out, double value);

std::string &
ocs_double_append(std::string &out, double value);
std::string &
ocs_double_append(std::string &out, double value, ocs::CEntry::Type type);

// bridges for the callers that still write into a dstring (CS-3463): sge_get_dominant_stringval() and
// sge_jsv_script.cc in libs/sgeobj, utilization_print_to_dstring() in libs/sched, sge_exec_job_get_limit() in execd
bool
double_print_time_to_dstring(double value, dstring *string);
bool
double_print_time_to_dstring(double value, dstring *string, bool with_microseconds);
bool
double_print_memory_to_dstring(double value, dstring *string);
bool
double_print_int_to_dstring(double value, dstring *string);
bool
double_print_to_dstring(double value, dstring *string);
bool
double_print_to_dstring(double value, dstring *string, ocs::CEntry::Type type);

bool
ulong_parse_date_time_from_string(uint32_t *this_ulong,
                                  ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *date_str);

bool
ulong_parse_centry_type_from_string(uint32_t *this_ulong,
                                    ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string);

bool
ulong_parse_centry_relop_from_string(uint32_t *this_ulong,
                                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string);

bool 
ulong_parse_from_string(uint32_t *this_ulong,
                        ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string);

std::pair<bool, ocs::tom::ListPtr<ocs::tom::ULNG>>
ulong_list_parse_from_string(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string, const char *delimitor);

bool
ulong_parse_priority(ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *valp, const char *priority_str);

bool
ulong_parse_binding_amount(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int *valp, const char *bamount_str);

bool
ulong_parse_task_concurrency(ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *valp, const char *task_concurrency_str);
