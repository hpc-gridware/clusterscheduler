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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Accessors for the configuration file execd passes to shepherd
 *
 * See config_file.cc for how the list is held and how #replace_params expands
 * `$variable` references against it.
 */

#include <string>
#include <cinttypes>

#include <sgeobj/ocs_CEntry.h>

/**
 * @brief Last error text stored by #set_error
 *
 * @todo this is potentially very dangerous — a single global buffer shared by
 *       every caller in the process
 */
extern char err_msg[];
void set_error(const char *err_str);

int read_config(const char *fname);

char *get_conf_val(const char *name);

char *search_conf_val(const char *name);

char *search_nonone_conf_val(const char *name);

int replace_params(const char *src, char *dst, int dst_len, const char **allowed);

bool config_is_absolute_script_path(const char *path);

void delete_config();

void add_config_entry(const char *name, const char *value);

void set_conf_val(const char *name, const char *value);

bool parse_bool_param(const char *string, const char *variable, bool *value);

bool parse_int_param(const char *input, const char *variable, int *value, ocs::CEntry::Type type);

bool parse_time_param(const char *input, const char *variable, uint32_t *value);
bool parse_string_param(const char *input, const char *variable, std::string &value);

extern void (*config_errfunc)(const char *);

extern const char *pe_variables[];
extern const char *prolog_epilog_variables[];
extern const char *pe_alloc_rule_variables[];
extern const char *ckpt_variables[];
extern const char *ctrl_method_variables[];
extern const char *load_sensor_variables[];
