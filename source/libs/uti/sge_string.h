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
 * @brief String helpers: copying, splitting, joining and formatting
 */

#include <stdlib.h>
#include <stdbool.h>

/** @name Length limited printf formats for strings
 *
 * Every one of these truncates rather than overflowing, which is what makes
 * them safe to use with a fixed size buffer. Pick the one that matches what is
 * being printed: object names and paths have very different length limits.
 * @{
 */
#define SFQ  "\"%-.100s\""    ///< object name, quoted, cut at 100 characters
#define SFN  "%-.100s"        ///< object name, cut at 100 characters
#define SFN2 "%-.200s"        ///< string cut at 200 characters
#define SFN4 "%-.400s"        ///< string cut at 400 characters
#define SFNMAX "%-.2047s"     ///< string for a buffer of `MAX_STRING_SIZE`

/* File and directory paths. SFN/SFQ cut at 100 characters, which is right for
 * object names - verify_str_key() limits those anyway - but far too short for a
 * path: SGE_PATH_MAX is 1024, and a truncated path is worse than a missing one
 * because it still looks like a real one (CS-2457). Use these for a path. */
#define PFNMAX "%-.1023s"     ///< path, for a buffer of `SGE_PATH_MAX`
#define PFQMAX "\"%-.1023s\"" ///< path, quoted, for a buffer of `SGE_PATH_MAX`
#define SN_UNLIMITED  "%s"    ///< deliberately unlimited, use only where the length is known
/** @} */

/** @brief Parser state of #sge_strtok_r, the reentrant strtok variant
 *
 * Opaque: it owns the writable copy the tokens point into and is defined in sge_string.cc. It is created
 * by the first #sge_strtok_r call and released with #sge_free_saved_vars - never with free() or delete.
 * The header stays includable from C (the JNI code of libs/jdrmaa).
 */
struct saved_vars_s;

const char *sge_basename(const char *name, int delim);

size_t sge_strlen(const char *str);

char *sge_strtok(const char *str, const char *delimitor);

bool sge_has_whitespace(const char *s);

char *sge_strtok_r(const char *str, const char *delimitor,
                   struct saved_vars_s **last);

void sge_free_saved_vars(struct saved_vars_s *last);

int sge_strnullcasecmp(const char *a, const char *b);

int sge_strnullcmp(const char *a, const char *b);

int sge_patternnullcmp(const char *str, const char *pattern);

void sge_strip_blanks(char *str);

void sge_strip_trailing_blanks(char *str);

void sge_strip_slash_at_eol(char *str);

void sge_strtoupper(char *buffer, int max_len);

void sge_strtolower(char *buffer, int max_len);

int sge_strisint(const char *str);

char **sge_stramemncpy(const char *cp, char **cpp, int n);

void sge_strlcat(char *dst, const char *src, size_t dstsize);

size_t sge_strlcpy(char *dst, const char *src, size_t dstsize);

char **sge_stracasecmp(const char *cp, char **cpp);

void stra_printf(char *stra[]);

void sge_compress_slashes(char *str);

void sge_strip_quotes(char **pstr);

bool sge_str_is_number(const char *string);

const char *sge_str_move_left(char *start, char *substr);

void sge_str_reverse(char *string);

int sge_is_valid_filename2(const char *fname);

int sge_is_valid_filename(const char *fname);

/// case insensitive string compare, following the `strcmp` convention
#define SGE_STRCASECMP(a, b) strcasecmp(a, b)

#ifdef __cplusplus
// C++ only: the JNI code of libs/jdrmaa includes this header from C
#include <optional>
#include <string>
#include <vector>

std::optional<std::string> sge_dirname(const char *name, int delim);

std::optional<std::string> ocs_jobname(const char *name);

std::vector<std::string> stra_from_str(const char *source_str, const char *delim);

std::vector<char *> ocs_argv_from_strings(std::vector<std::string> &strings);

std::vector<char *> string_list(char *str, const char *delis);

std::optional<std::string> sge_replace_substring(const char *input, const char *search, const char *replace);
std::string ocs_env_file_encode_value(const char *value);
std::string ocs_env_file_decode_value(const char *value);
#endif
