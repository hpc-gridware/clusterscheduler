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
 * @brief Rendering objects as text, and parsing them back
 */

/** @def NO_SGE_COMPILE_DEBUG
 * @brief Compiles the rmon tracing out of this whole file
 *
 * Defined before `uti/sge_rmon_macros.h` is included, which turns every
 * #DENTER, #DRETURN and `DPRINTF` below into nothing. The calls are all still
 * written out, so the file reads as though it were traceable; it is not.
 */
#ifndef NO_SGE_COMPILE_DEBUG
#define NO_SGE_COMPILE_DEBUG
#endif

/** @def FLATFILE_LAYER
 * @brief The rmon layer this module would trace on
 *
 * Only ever passed to #DENTER, which the line above has already made empty.
 */
#define FLATFILE_LAYER BASIS_LAYER

/* system */
#include <algorithm>
#include <cstdio>
#include <string>
#include <optional>
#include <unordered_map>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>

/* #define USE_FOPEN */

#include <cerrno>
#include <cstring>
#include <cctype>
#include <unistd.h>

#include "uti/sge_log.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_tmpnam.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/sge.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"

#include "sgeobj/sge_job.h"
#include "sgeobj/config.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_feature.h"

#include "spool/sge_spooling_utilities.h"
#include "spool/msg_spoollib.h"
#include "spool/flatfile/ocs_spool_json.h"   /* CS-2313a: SP_FORM_JSON delegate */
#include "spool/flatfile/ocs_spool_fields.h"
#include "spool/flatfile/msg_spoollib_flatfile.h"
#include "spool/flatfile/sge_spooling_flatfile_scanner.h"
#include "spool/flatfile/sge_flatfile.h"
#include "tom/ocs_ElementCore.h"
#include "tom/ocs_Model.h"
#include "tom/ocs_Raw.h"

#include "msg_common.h"


const spool_flatfile_instr qconf_sub_name_value_space_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '=',
   ' ',
   '\0',
   '\0',
   &qconf_sub_name_value_space_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sfi = 
{
   nullptr,
   true,
   false,
   false,
   true,
   false,
   false,
   true,
   false,
   ' ',
   '\n',
   '\0',
   '\0',
   '\0',
   &qconf_sub_name_value_space_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_comma_list_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   ',',
   '\0',
   '\0',
   '\0',
   nullptr,
   {NoName, NoName, NoName}
};

const spool_flatfile_instr qconf_name_value_list_sfi = 
{
   nullptr,
   true,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '=',
   '\n',
   ',',
   '\0',
   '\0',
   &qconf_sub_comma_list_sfi,
   {
      STN_children,
      STN_id,
      STN_version
   }
};

const spool_flatfile_instr qconf_sub_name_list_sfi =
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '%',
   ':',
   '\0',
   '\0',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_sub_name_value_comma_sfi =
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '%',
   ':',
   '{',
   '}',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_name_value_comma_sfi =
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '=',
   ',',
   '\0',
   '\0',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_comma_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '\0',
   ',',
   '\0',
   '\0',
   &qconf_sub_name_value_space_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_param_sfi = 
{
   nullptr,
   true,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '\n',
   '\0',
   '\0',
   '\0',
   &qconf_sub_comma_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_param_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   true,
   false,
   true,
   false,
   '\0',
   ' ',
   '\0',
   '\0',
   '\n',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_comma_sfi = 
{
   nullptr,
   true,
   false,
   false,
   true,
   false,
   false,
   true,
   false,
   ' ',
   '\n',
   '\0',
   '\0',
   '\0',
   &qconf_sub_name_value_comma_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_ce_sfi = 
{
   nullptr,
   true,
   false,
   false,
   true,
   false,
   false,
   true,
   false,
   ' ',
   '\n',
   '\0',
   '\0',
   '\0',
   &qconf_sub_name_value_space_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_ce_list_sfi = 
{
   nullptr,
   false,
   true,
   true,
   false,
   true,
   false,
   true,
   false,
   '\0',
   ' ',
   '\0',
   '\0',
   '\n',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_cat_sfi =
{
   nullptr,
   true,
   false,
   false,
   true,
   false,
   false,
   true,
   false,
   ' ',
   '\n',
   '\0',
   '\0',
   '\0',
   &qconf_sub_name_value_space_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_cat_list_sfi =
{
   nullptr,
   false,
   true,
   false,
   false,
   true,
   false,
   true,
   false,
   '\0',
   ' ',
   '\0',
   '\0',
   '\n',
   nullptr,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_rqs_sfi = 
{
   nullptr,
   true,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   '\0',
   ' ',
   '\0',
   '\0',
   '\n',
   &qconf_sub_name_value_comma_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_spool_usage_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   '\0',
   ' ',
   '\0',
   '\0',
   ';',
   &qconf_sub_name_value_comma_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_rqs_sfi = 
{
   nullptr,
   true,
   false,
   false,
   false,
   false,
   true,
   true,
   true,
   ' ',
   '\n',
   '\0',
   '{',
   '}',
   &qconf_sub_rqs_sfi,
   { NoName, NoName, NoName }
};

const spool_flatfile_instr qconf_sub_name_value_comma_braced_sfi = 
{
   nullptr,
   false,
   false,
   false,
   false,
   false,
   false,
   true,
   false,
   '\0',
   '=',
   ',',
   '[',
   ']',
   &qconf_sub_name_value_comma_sfi,
   { NoName, NoName, NoName }
};


static void spool_flatfile_add_line_breaks(std::string &buffer);

/** @brief Decide whether long lines are broken
 *
 * @param line_breaks what the caller asked for
 * @return true when the buffer shall be wrapped
 */
static bool
spool_flatfile_wants_line_breaks(spool_flatfile_line_breaks line_breaks) {
   switch (line_breaks) {
      case SP_LINE_BREAKS_ON:
         return true;
      case SP_LINE_BREAKS_OFF:
         return false;
      case SP_LINE_BREAKS_ENV:
      default:
         return getenv("SGE_SINGLE_LINE") == nullptr;
   }
}

#ifdef DEBUG_FLATFILE
bool flatfile_debugging = true;

#define FF_DEBUG(msg) \
if (flatfile_debugging) {\
   debug_flatfile(msg, spool_line, *token, spool_text, end_token); \
}

static void debug_flatfile(const char *msg, int line, int token,
                           const char *buffer, const char *end_token) {
   DENTER(FLATFILE_LAYER);

   const char *text;
   const char *et;

   if (token == 0) {
      text = "<EOF>";
   } else if (*buffer == '\n') {
      text = "<NEWLINE>";
   } else {
      text = buffer;
   }

   if (end_token == nullptr) {
      et = "<nullptr>";
   } else {
      et = end_token;
   }
   
   DPRINTF(("%-20s: line %4d, token %2d, text " SFQ ", end_token = " SFQ "\n",
            msg, line, token, text, et));

   DRETURN_VOID;
}
#else
/** @def FF_DEBUG
 * @brief Trace one step of the parser, naming the token it is looking at
 *
 * @param msg what the parser is about to do
 *
 * @note `DEBUG_FLATFILE` is not defined anywhere in the tree, so this and
 *       `debug_flatfile()` are unreachable. Defining it would not help
 *       either: `debug_flatfile()` prints through `DPRINTF`, which
 *       #NO_SGE_COMPILE_DEBUG at the top of this same file has already
 *       silenced. Two switches, one of them permanently off.
 */
#define FF_DEBUG(msg)
#endif


/**
 * @brief A delimiter as it is shown in a parse error message
 *
 * Returned by value: before CS-3555 the character was written into a function-static buffer, which a second
 * caller, e.g. in another thread, would have overwritten.
 *
 * @param c the delimiter
 * @return `<NEWLINE>` for a newline, else the character itself; a `'\0'` gives an empty string, as before
 */
[[nodiscard]] static std::string
output_delimiter(const char c) {
   if (c == '\n') {
      return "<NEWLINE>";
   }
   // the terminating '\0' of the old two-byte buffer made '\0' an empty text
   return c == '\0' ? std::string{} : std::string(1, c);
}

/**
 * @brief The end token of a nested level: the end token of the outer level plus a character
 *
 * @param end_token the end token of the outer level, nullptr for none
 * @param new_end_token the character to append, `'\0'` appends nothing
 * @return the end token, never cut
 */
[[nodiscard]] static std::string
get_end_token(const char *const end_token, const char new_end_token) {
   std::string buffer = end_token != nullptr ? end_token : "";

   if (new_end_token != '\0') {
      buffer += new_end_token;
   }

   return buffer;
}

static bool check_end_token(const char *end_token, const char act_char) {
   bool ret = false;

   if (end_token !=  nullptr && act_char != '\0') {
      if (strchr(end_token, act_char) != nullptr) {
         ret = true;
      }
   }

   return ret;
}

static bool is_delimiter(int token) {
   bool ret = false;
   
   if (token == SPFT_DELIMITER || token == SPFT_NEWLINE || 
       token == SPFT_WHITESPACE) {
       ret = true;
   }

   return ret;
}


static bool 
spool_flatfile_write_object_fields(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawElement object,
                                   std::string &buffer,
                                   const spool_flatfile_instr *instr,
                                   const spooling_field *fields, bool recurse,
                                   bool root);

static bool
spool_flatfile_write_list_fields(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list,
                                 std::string &buffer,
                                 const spool_flatfile_instr *instr,
                                 const spooling_field *fields, bool recurse, const char *list_name);

#ifdef USE_FOPEN
static FILE *
spool_flatfile_open_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                         const spool_flatfile_destination destination,
                         const char *filepath_in,
                         std::string &filepath_out);

static bool
spool_flatfile_close_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, FILE *fd, const char *filepath,
                          const spool_flatfile_destination destination);
#else
int
spool_flatfile_open_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                         const spool_flatfile_destination destination,
                         const char *filepath_in,
                         std::string &filepath_out);

static bool
spool_flatfile_close_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int fd, const char *filepath,
                          const spool_flatfile_destination destination);
#endif

static std::optional<std::string>
spool_flatfile_write_data(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const void *data, int data_len,
                          spool_flatfile_destination destination, const char *filepath, ocs::OutputBuffer *out_buffer);

static ocs::tom::RawElementPtr
_spool_flatfile_read_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                            ocs::tom::RawElement root, const spool_flatfile_instr *instr, const spooling_field *fields,
                            int fields_out[], int *token, const char *end_token, bool parse_values);

static void
_spool_flatfile_read_live_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::RawElement object,
                                 ocs::tom::RawElementPtr *created, const ocs::tom::FieldDescr *descr,
                                 ocs::tom::RawElement root, const spool_flatfile_instr *instr,
                                 const spooling_field *fields, int fields_out[], int *token, const char *end_token,
                                 bool parse_values);

static ocs::tom::RawListPtr
_spool_flatfile_read_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                           const spool_flatfile_instr *instr, const spooling_field *fields, int fields_out[],
                          int *token, const char *end_token, bool parse_values, const char *list_name);

static std::vector<spooling_field> get_recursion_field_list(const spool_flatfile_instr *instr);

/* The type dependent parts of the walkers below. Every row carries the
 * spooling record of its field (spool/ocs_spool_field_info.h): a row generated
 * from a typed field table at compile time, a row built at run time -
 * spool_get_fields_to_spool(), the recursion row of the share tree - from
 * ocs_spool_field_ops_of(). These are called per field, so they have no
 * DENTER, as the field callbacks have none. */

/**
 * @brief Whether the field of a row is a list
 * @param field the row
 * @return true for a list field
 */
static bool
ocs_spool_row_is_list(const spooling_field &field) {
   return field.ops->type == ocs::tom::FieldType::List;
}

/**
 * @brief Whether the field of a row is an unsigned 32 bit number
 * @param field the row
 * @return true for an unsigned 32 bit field
 */
static bool
ocs_spool_row_is_uint32(const spooling_field &field) {
   return field.ops->type == ocs::tom::FieldType::Uint32;
}

/**
 * @brief Append the value of a row's field that is no list
 *
 * Converted by ocs_spool_append_value() through the row's record: a number, a bool, a string or a host name in
 * the default form of its type, a field of a symbolic kind (#ocs_spool_field_ops::symbolic) as a word. A list, an
 * object or a reference field yields false; an element that lacks the field yields false and the old message.
 *
 * @param[out] out receives the value, appended
 * @param field the row
 * @param object the element
 * @param answer_list receives the messages
 * @return true if a value was appended, false if nothing could be rendered
 */
static bool
ocs_spool_row_append(std::string &out, const spooling_field &field, const ocs::tom::ConstRawElement object,
                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   return ocs_spool_append_value(out, *field.ops, object, answer_list);
}

/**
 * @brief The list of a row's list field
 *
 * The caller has tested that the element holds the field, so the checked read does not throw.
 *
 * @param field the row, of a list field
 * @param object the element, holding the field
 * @return a handle on the list, empty if unset
 * @throw ocs::tom::FieldException if the element does not hold the field
 */
static ocs::tom::ConstRawList
ocs_spool_row_get_list(const spooling_field &field, const ocs::tom::ConstRawElement object) {
   return object.get<ocs::tom::ConstRawList>(field.nm);
}

/**
 * @brief The descriptor of the elements of a row's list field
 * @param field the row, of a list field
 * @return the descriptor, nullptr if the field has no sub-type
 */
static const ocs::tom::FieldDescr *
ocs_spool_row_sub_descr(const spooling_field &field) {
   return field.ops->sub_descr;
}

/**
 * @brief Store a list read for a row's list field
 *
 * The caller has tested that the element holds the field, and the list was created with the sub-type the row's
 * record names, so the checked store does not throw.
 *
 * @param field the row, of a list field
 * @param object the element, holding the field
 * @param list the owner of the list, of the field's sub-type, or an empty owner to clear the field; taken over
 * @throw ocs::tom::FieldException if the element does not hold the field or the list is of another sub-type; the
 *        list is freed then
 */
static void
ocs_spool_row_set_list(const spooling_field &field, const ocs::tom::RawElement object, ocs::tom::RawListPtr list) {
   object.set(field.nm, std::move(list));
}

/**
 * @brief Align object output
 *
 * Computes the maximum length of the field names stored in `fields`
 * and sets the width value for all fields stored in `fields` to this
 * maximum.
 *
 * @param answer_list answer list used to report errors
 * @param fields field description used for alignment
 *
 * @return true on success, false if an error occurred
 *
 * @see #spool_flatfile_align_list
 */
bool spool_flatfile_align_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, spooling_field *fields) {
   DENTER(FLATFILE_LAYER);

   int i;
   size_t width = 0;

   SGE_CHECK_POINTER_FALSE(fields, answer_list);

   for (i = 0; fields[i].nm != NoName; i++) {
      width = std::max(width, sge_strlen(fields[i].name));
   }

   for (i = 0; fields[i].nm != NoName; i++) {
      fields[i].width = static_cast<int>(width);
   }

   DRETURN(true);
}


/**
 * @brief Align list data for table output
 *
 * Computes the maximum width of field name and field contents for
 * fields described in `fields` and data in `list`.
 * Stores the computed maxima in `fields`.
 *
 * @param answer_list answer list for error reporting
 * @param list list with data to align
 * @param fields field description
 * @param padding extra columns added to every computed width
 *
 * @return true on success, else false
 *
 * @note Sublists are not regarded.
 *
 * @see #spool_flatfile_align_object
 */
bool spool_flatfile_align_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ListData *list,
                               spooling_field *fields, int padding) {
   DENTER(FLATFILE_LAYER);
   // reused for every value
   std::string buffer;
   int i;

   SGE_CHECK_POINTER_FALSE(list, answer_list);
   SGE_CHECK_POINTER_FALSE(fields, answer_list);

   for (i = 0; fields[i].nm != NoName; i++) {
      fields[i].width = sge_strlen(fields[i].name);
   }

   for (const ocs::tom::ConstRawElement object : ocs::tom::ConstRawList(list)) {
      for (i = 0; fields[i].nm != NoName; i++) {
         buffer.clear();
         // a field without a text form counts as an empty value, as the nullptr of the sge_dstring buffer form did
         ocs_spool_row_append(buffer, fields[i], object, answer_list);
         fields[i].width = std::max(static_cast<size_t>(fields[i].width), buffer.size() + padding);
      }
   }

   DRETURN(true);
}

/**
 * @brief Write (spool) a complete list
 *
 * Writes all data of a list according to the directives given with the
 * parameters.
 * Which fields to write can either be passed to the function by setting
 * the parameter `fields_in`, or the function will generate this information
 * using the spooling instructions passed in `instr`.
 * `destination` defines the spooling destination, e.g. to stdout, to
 * a temporary file, to a named file (name is passed in `filepath`.
 * The data format to use (e.g. ASCII format) is passed in `format`.
 * On success, the function returns the name of the output file/stream.
 * It is in the responsibility of the caller to free the memory used
 * by the file/stream name.
 *
 * @param answer_list for error reporting
 * @param list list to write
 * @param fields_in optional, field description
 * @param instr spooling instructions
 * @param destination destination
 * @param format format
 * @param filepath if destination == SP_DEST_SPOOL, path to the spool file
 * @param print_header prepend the product version as a comment line; ASCII
 *                     output only
 * @param out_buffer the buffer to append to when `destination` is #SP_DEST_STREAM
 * @param line_breaks whether long lines are broken, see
 *                    #spool_flatfile_line_breaks
 *
 * @return on success the name of the spool file / buffer, else std::nullopt;
 *         when the fields cannot be written, nothing is written and an
 *         existing file is kept (CS-3217)
 *
 * @see #spool_flatfile_write_object
 */
std::optional<std::string>
spool_flatfile_write_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ListData *list,
                          const spooling_field *fields_in, const spool_flatfile_instr *instr,
                          const spool_flatfile_destination destination, const spool_flatfile_format format,
                          const char *filepath, bool print_header, ocs::OutputBuffer *out_buffer,
                          spool_flatfile_line_breaks line_breaks) {
   DENTER(FLATFILE_LAYER);

   std::string char_buffer;
   const spooling_field *fields = nullptr;
   spooling_field *my_fields = nullptr;

   if (list == nullptr || instr == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_NULLELEMENTPASSEDTO_S,
                              __func__);
      DRETURN(std::nullopt);
   }

   /* if fields are passed, use them, else retrieve them from instructions */
   if (fields_in != nullptr) {
      fields = fields_in;
   } else { 
      my_fields = spool_get_fields_to_spool(answer_list, ocs::tom::ConstRawList(list).descr(),
                                            instr->spool_instr);
      if (my_fields == nullptr) {
         /* message generated in spool_get_fields_to_spool */
         DRETURN(std::nullopt);
      }

      if (format == SP_FORM_ASCII) {
         if (instr->align_names || instr->align_data) {
            if (!spool_flatfile_align_list(answer_list, list, my_fields, 0)) {
               /* message generated in spool_flatfile_align_object */
               my_fields = spool_free_spooling_fields(my_fields);
               DRETURN(std::nullopt);
            }
         }
      }

      fields = my_fields;
   }

   switch (format) {
      case SP_FORM_ASCII:
         if (print_header) {
            ocs_spoolmsg_append(char_buffer, COMMENT_CHAR, ocs_feature_product_name(FS_VERSION).c_str());
         }

         if (instr->show_field_header) {
            int i = 0;
            int len = 0;

            char_buffer.push_back(COMMENT_CHAR);

            for (i = 0; fields[i].nm != NoName; i++) {
               len += fields[i].width + (i?1:0);
               ocs::uti::sprintf_append(char_buffer, "%-*s", fields[i].width + (i?1:0), fields[i].name);
            }

            char_buffer.push_back('\n');
            char_buffer.push_back(COMMENT_CHAR);

            if (len > 0) {
               char_buffer.append(static_cast<size_t>(len), '-');
            }

            char_buffer.push_back('\n');
         }
         
         if (!spool_flatfile_write_list_fields(answer_list, list, char_buffer, instr, fields, false, nullptr)) {
            /* in case of errors, messages are in answer_list; nothing is written, so an
             * existing file is kept rather than replaced by a newline (CS-3217) */
            char_buffer.clear();
            break;
         }

         if (instr->record_end != '\n') {
            char_buffer.push_back('\n');
         }

         if (instr->show_footer) {
            char_buffer.append("# ");
            char_buffer.append(MSG_COMPLEX_STARTSCOMMENTBUTNOSAVE);
            char_buffer.push_back('\n');
         }

         if (!print_header && instr->show_field_names &&
             spool_flatfile_wants_line_breaks(line_breaks)) {
            spool_flatfile_add_line_breaks(char_buffer);
         }
         break;
      case SP_FORM_JSON:
         /* CS-2313a: delegate to the JSON module (libs/spool/json) */
         if (!spool_json_write_list(answer_list, list, fields, char_buffer)) {
            char_buffer.clear();
         }
         break;
      case SP_FORM_XML:
      case SP_FORM_PACKED:
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_SPOOL_FORMATNOTSUPPORTED_S,
                                 "XML and packed");
         // nothing is written, the buffer stays empty
         char_buffer.clear();
         break;
   }

   if (char_buffer.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, MSG_FLATFILE_NODATATOSPOOL);
      if(my_fields != nullptr) {
         my_fields = spool_free_spooling_fields(my_fields);
      }
      DRETURN(std::nullopt);
   }

   std::optional<std::string> result = spool_flatfile_write_data(answer_list, char_buffer.data(),
                                                                 static_cast<int>(char_buffer.size()), destination,
                                                                 filepath, out_buffer);

   /* if we created our own fields */
   if (my_fields != nullptr) {
      my_fields = spool_free_spooling_fields(my_fields);
   }

   DRETURN(result);
}

/**
 * @brief Write (spool) a single object
 *
 * The single object counterpart of #spool_flatfile_write_list. Which fields
 * are written comes either from `fields_in` or, when that is nullptr, from
 * the #spool_flatfile_instr::spool_instr of `instr`.
 *
 * @param answer_list    for error reporting
 * @param object         the object to write
 * @param is_root        false while recursing into the children of a share
 *                       tree node, so that #recursion_info_t::supress_field is
 *                       written for the root element only
 * @param fields_in      optional field description; generated from `instr`
 *                       when nullptr
 * @param instr          the layout to write in
 * @param destination    stdout, stderr, a temporary file or a named file
 * @param format         ASCII, XML, packed or JSON
 * @param filepath       the file to write when `destination` is #SP_DEST_SPOOL
 * @param print_header   prepend the product version as a comment line; ASCII
 *                       output only
 * @param json_type_name overrides the `$id` type that JSON output would
 *                       otherwise derive from the content
 * @param out_buffer     the buffer to append to when `destination` is
 *                       #SP_DEST_STREAM
 *
 * @return on success the name of the file or buffer written, else std::nullopt;
 *         when the fields cannot be written, nothing is written and an
 *         existing file is kept (CS-3217)
 *
 * @see #spool_flatfile_write_list, #spool_flatfile_read_object
 */
std::optional<std::string>
spool_flatfile_write_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ElementData *object,
                            bool is_root, const spooling_field *fields_in, const spool_flatfile_instr *instr,
                            const spool_flatfile_destination destination, const spool_flatfile_format format,
                            const char *filepath, bool print_header, const char *json_type_name,
                            ocs::OutputBuffer *out_buffer,
                            spool_flatfile_line_breaks line_breaks) {
   DENTER(FLATFILE_LAYER);

   std::string char_buffer;
   spooling_field *my_fields = nullptr;

   if (object == nullptr || instr == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_NULLELEMENTPASSEDTO_S,
                              __func__);
      DRETURN(std::nullopt);
   }

   /* if no fields are passed, retrieve them from instructions */
   if (fields_in == nullptr) {
      my_fields = spool_get_fields_to_spool(answer_list, 
                                            object_get_type(object), 
                                            instr->spool_instr);
      if (my_fields == nullptr) {
         /* message generated in spool_get_fields_to_spool */
         DRETURN(std::nullopt);
      }

      if (format == SP_FORM_ASCII) {
         if (instr->align_names) {
            if (!spool_flatfile_align_object(answer_list, my_fields)) {
               /* message generated in spool_flatfile_align_object */
               my_fields = spool_free_spooling_fields(my_fields);
               DRETURN(std::nullopt);
            }
         }
      }

      fields_in = my_fields;
   }   

   switch (format) {
      case SP_FORM_ASCII:
         if (print_header) {
            ocs_spoolmsg_append(char_buffer, COMMENT_CHAR, ocs_feature_product_name(FS_VERSION).c_str());
         }

         if (!spool_flatfile_write_object_fields(answer_list, object, char_buffer, instr, fields_in, false,
                                                 is_root)) {
            /* in case of errors, messages are in answer_list; nothing is written, so an
             * existing file is kept rather than replaced by a newline (CS-3217) */
            char_buffer.clear();
            break;
         }

         char_buffer.push_back('\n');

         if (!print_header && instr->show_field_names &&
             spool_flatfile_wants_line_breaks(line_breaks)) {
            spool_flatfile_add_line_breaks(char_buffer);
         }
         break;
      case SP_FORM_JSON: {
         /* CS-2313a: delegate to the JSON module (libs/spool/json). An explicit
          * json_type_name overrides the content-derived $id type for objects whose
          * type cannot be resolved by content (EH shares its name field with AH;
          * SC has no primary key). */
         const bool ok = json_type_name != nullptr
            ? spool_json_write_typed_object(answer_list, object, fields_in, json_type_name, char_buffer)
            : spool_json_write_object(answer_list, object, fields_in, char_buffer);
         if (!ok) {
            char_buffer.clear();
         }
         break;
      }
      case SP_FORM_XML:
      case SP_FORM_PACKED:
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_SPOOL_FORMATNOTSUPPORTED_S,
                                 "XML and packed");
         // nothing is written, the buffer stays empty
         char_buffer.clear();
         break;
   }

   if (char_buffer.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, MSG_FLATFILE_NODATATOSPOOL);
      if (my_fields != nullptr) {
         my_fields = spool_free_spooling_fields(my_fields);
         fields_in = nullptr;
      }
      DRETURN(std::nullopt);
   } 

   std::optional<std::string> result = spool_flatfile_write_data(answer_list, char_buffer.data(),
                                                                 static_cast<int>(char_buffer.size()), destination,
                                                                 filepath, out_buffer);

   /* if we created our own fields */
   if (my_fields != nullptr) {
      my_fields = spool_free_spooling_fields(my_fields);
      fields_in = nullptr;
   }

   DRETURN(result);
}

/**
 * @brief Open a spooling file or stream as described by @p destination.
 *
 * Streams are locked to handle concurrent access by multiple threads.
 * - SP_DEST_TMP: a temporary file is opened (via sge_tmpnam, mode 0600).
 * - SP_DEST_SPOOL: the file named by @p filepath_in is created/opened. Spool
 *   files hold authoritative cluster state and are created owner-only (0600,
 *   never group-/world-accessible) with O_TRUNC and O_NOFOLLOW; confidentiality
 *   must not depend on the daemon umask, and the create must not follow a
 *   pre-planted symlink (CS-2352, CWE-732/CWE-276). The mode of a file that
 *   already exists is set to 0600 as well, O_CREAT alone would keep it.
 * - SP_DEST_STDOUT / SP_DEST_STDERR: the corresponding standard stream.
 *
 * The name of the file/stream opened is returned in @p filepath_out. Use
 * spool_flatfile_close_file() to close the result.
 *
 * @param[out] answer_list  for error reporting
 * @param[in]  destination  what to open (spool file, temp file, std stream)
 * @param[in]  filepath_in  target filename for SP_DEST_SPOOL (optional otherwise)
 * @param[out] filepath_out name of the file/stream to open, also set when opening it failed
 * @return on success the open fd (or FILE* under USE_FOPEN); -1/nullptr on error
 *
 * @see spool_flatfile_close_file()
 */
#ifdef USE_FOPEN
static FILE *
#else
int
#endif
spool_flatfile_open_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                         const spool_flatfile_destination destination,
                         const char *filepath_in,
                         std::string &filepath_out) {
   DENTER(FLATFILE_LAYER);

#ifdef USE_FOPEN
   FILE *fd = nullptr;
#else
   int fd = -1;
#endif

   filepath_out.clear();

   switch (destination) {
      case SP_DEST_SPOOL:
         /* check file name */
         if (filepath_in == nullptr || filepath_in[0] == '\0') {
            answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_INVALIDFILENAMENULLOREMPTY);
            DRETURN(fd);
         }
   
         /* open file */
#ifdef USE_FOPEN
         fd = fopen(filepath_in, "w");
         if (fd == nullptr) {
#else
         // Spool files hold authoritative cluster state: create them owner-only
         // (0600), never group-/world-accessible, and do not rely on the daemon
         // umask for confidentiality. O_TRUNC overwrites any stale temp cleanly;
         // O_NOFOLLOW refuses to follow a pre-planted symlink at the target
         // (CS-2352, CWE-732/CWE-276).
         fd = open(filepath_in, O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW, S_IRUSR|S_IWUSR);
         // O_CREAT does not change the mode of a file that already exists (e.g. a
         // temp file left behind by an older version) - set it explicitly
         if (fd != -1 && fchmod(fd, S_IRUSR|S_IWUSR) != 0) {
            const int saved_errno = errno;
            close(fd);
            fd = -1;
            errno = saved_errno;
         }
         if (fd == -1) {
#endif
            answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_ERROROPENINGFILEFORWRITING_SS, 
                                    filepath_in, ocs_strerror(errno));
         }

         filepath_out = filepath_in;
         break;
      case SP_DEST_TMP:
         {
            char buffer[SGE_PATH_MAX];
            std::string tmp_name_error;

            /* get filename for temporary file, pass buffer to make it
             * thread safe.
             */
            filepath_in = sge_tmpnam(buffer, &fd, tmp_name_error);
            if (filepath_in == nullptr) {
               // the text carries the path of $TMPDIR: an argument, never the format
               if (!tmp_name_error.empty()) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, "%s",
                                          tmp_name_error.c_str());
               } else {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_ERRORGETTINGTMPNAM_S, ocs_strerror(errno));
               }
               DRETURN(fd);
            }

            filepath_out = filepath_in;
         }   
         break;
      case SP_DEST_STDOUT:
#ifndef USE_FOPEN
         fd = 1;
#endif

         flockfile(stdout);
         fflush(stdout);
         filepath_out = "<stdout>";
         break;
      case SP_DEST_STDERR:
#ifndef USE_FOPEN
         fd = 2;
#endif

         flockfile(stderr);
         fflush(stderr);
         filepath_out = "<stderr>";
         break;
      case SP_DEST_STREAM:
         /* handled in spool_flatfile_write_data(), no file handle involved */
         break;
   }

   DRETURN(fd);
}

/**
 * @brief Close spool file / stream
 *
 * Closes the given file or stream.
 * Streams (stdout, strerr) are not really closed, but just unlocked.
 *
 * @param answer_list to return errors
 * @param file file handle to close
 * @param filepath filename
 * @param destination destination
 *
 * @return true on success, else false
 *
 * @see #spool_flatfile_open_file
 */
#ifdef USE_FOPEN
static bool 
spool_flatfile_close_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, FILE *fd, const char *filepath,
                          const spool_flatfile_destination destination)
#else
static bool 
spool_flatfile_close_file(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int fd, const char *filepath,
                          const spool_flatfile_destination destination)
#endif
{
   switch (destination) {
      case SP_DEST_TMP:
      case SP_DEST_SPOOL:
#ifdef USE_FOPEN
         fclose(fd);
#else
         if (close(fd) == -1) {
            fd = -1;
            answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_ERRORCLOSINGFILE_SS,
                                    filepath != nullptr ? filepath : "<null>",
                                    ocs_strerror(errno));
            return false;
         }
#endif
         break;
      case SP_DEST_STDOUT:
         fflush(stdout);
         funlockfile(stdout);
         break;
      case SP_DEST_STDERR:
         fflush(stderr);
         funlockfile(stderr);
         break;
      case SP_DEST_STREAM:
         /* handled in spool_flatfile_write_data(), no file handle involved */
         break;
   }

   return true;
}

/**
 * @brief Write the rendered bytes to the destination
 *
 * The single sink of both write functions: everything they produce ends up
 * here as one buffer. #SP_DEST_STREAM appends it to the caller's buffer and is
 * handled before any file handle is opened, because a buffer needs neither a
 * path nor the locking the standard streams get (CS-1841). Appending to memory
 * cannot fail, so this destination reports no write error.
 *
 * @param answer_list for error reporting
 * @param data        the rendered bytes
 * @param data_len    their length
 * @param destination where to put them
 * @param filepath    the file to write when `destination` is #SP_DEST_SPOOL
 * @param out_buffer  the buffer to append to when `destination` is
 *                    #SP_DEST_STREAM
 *
 * @return on success the name of the file written, `<stream>` for the buffer, else std::nullopt
 */
static std::optional<std::string>
spool_flatfile_write_data(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const void *data, const int data_len,
                          const spool_flatfile_destination destination, const char *filepath,
                          ocs::OutputBuffer *out_buffer) {
   DENTER(FLATFILE_LAYER);

   if (data == nullptr || (destination == SP_DEST_STREAM && out_buffer == nullptr)) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_NULLELEMENTPASSEDTO_S,
                              __func__);
      DRETURN(std::nullopt);
   }

   if (destination == SP_DEST_STREAM) {
      out_buffer->append(std::string_view(static_cast<const char *>(data), static_cast<std::size_t>(data_len)));
      DRETURN(std::string("<stream>"));
   }

   PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);

   /* open/get filehandle */
   std::string result;
#ifdef USE_FOPEN
   FILE *fd = spool_flatfile_open_file(answer_list, destination, filepath, result);
   if (fd == nullptr) {
#else
   const int fd = spool_flatfile_open_file(answer_list, destination, filepath, result);
   if (fd == -1) {
#endif
      /* message generated in spool_flatfile_open_file */
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      DRETURN(std::nullopt);
   }

   /* write data */
#ifdef USE_FOPEN
   if (fwrite(data, sizeof(char), data_len, fd) != data_len)
#else
   if (write(fd, (char *)data, strlen((char *)data)) != data_len)
#endif
   {
      answer_list_add_sprintf(answer_list, STATUS_EDISK,
                              ANSWER_QUALITY_ERROR, MSG_ERRORWRITINGFILE_SS,
                              result.c_str(), ocs_strerror(errno));
      spool_flatfile_close_file(answer_list, fd, result.c_str(), destination);
      // remove the half-written file; for SP_DEST_TMP its name is only in result, filepath is nullptr
      if (destination == SP_DEST_TMP || destination == SP_DEST_SPOOL) {
         unlink(result.c_str());
      }
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      DRETURN(std::nullopt);
   }

   /* close file */
   if (!spool_flatfile_close_file(answer_list, fd, result.c_str(), destination)) {
      /* message generated in spool_flatfile_close_file */
      if (destination == SP_DEST_TMP || destination == SP_DEST_SPOOL) {
         unlink(result.c_str());
      }
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      DRETURN(std::nullopt);
   }
   PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);

   DRETURN(result);
}

/**
 * @brief Write the fields of one object
 *
 * Walks the rows of @p fields; the type dependent parts - list or value, the
 * value's format, the list of a list field - come from the record of a
 * row (see ocs_spool_row_is_list() and its siblings), read with the checked
 * accessors. A field the element lacks is skipped with a warning, a field without a text form (an object or a
 * reference field) is skipped without a message. A field writer that fails, or a sublist that cannot be written,
 * ends the walk with an error that names the field (CS-3229); the text written so far is incomplete then.
 *
 * @param answer_list receives the messages
 * @param object the object to write
 * @param buffer receives the text, appended
 * @param instr the layout
 * @param fields the rows to write, terminated by a `NoName` row
 * @param recurse the share tree's second pass: every field is preceded by a
 *                field delimiter, also the first
 * @param root the object is the root of a share tree, so the field
 *             #recursion_info_t::supress_field is written
 * @return true, also if fields were skipped; false if a pointer argument is nullptr or a field could not be
 *         written
 */
static bool
spool_flatfile_write_object_fields(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ConstRawElement object,
                                   std::string &buffer,
                                   const spool_flatfile_instr *instr,
                                   const spooling_field *fields, bool recurse,
                                   bool root) {
   DENTER(FLATFILE_LAYER);

   int i;
   bool ret = true;
   bool first_field = true;
   // reused for every field
   std::string field_name;
   std::string field_buffer;
   std::string value;
   // whether a field name was written in this call: a sublist is passed the name buffer from then on, also for a
   // field without a name (empty then), and nullptr before, as the reused sge_dstring buffer gave its text
   bool field_name_written = false;

   int supress_field;
   char field_delimiter;
   char name_value_delimiter;
   bool show_field_names;
   bool record_start_end_newline;
   bool show_empty_fields;
   bool align_data;

   SGE_CHECK_POINTER_FALSE(object.raw(), answer_list);
   SGE_CHECK_POINTER_FALSE(instr, answer_list);
   SGE_CHECK_POINTER_FALSE(fields, answer_list);

   supress_field = instr->recursion_info.supress_field;
   field_delimiter = instr->field_delimiter;
   name_value_delimiter = instr->name_value_delimiter;
   show_field_names = instr->show_field_names;
   record_start_end_newline = instr->record_start_end_newline;
   show_empty_fields = instr->show_empty_fields;
   align_data = instr->align_data;
 
   /* loop over all fields */
   for (i = 0; fields[i].nm != NoName; i++) {
      const int nm = fields[i].nm;
      const char *name = fields[i].name;

      /* If this isn't the root node, and this is the field we're supposed to
       * supress, skip it. */
      if (!root && (supress_field == nm)) {
         continue;
      }
      
      if (!object.has(nm)) {
         answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC,
                                 ANSWER_QUALITY_WARNING, 
                                 MSG_NMNOTINELEMENT_S,
                                 ocs::tom::field_name(nm));
         continue;
      }

      field_name.clear();
      field_buffer.clear();

      /* if not first field, output field_delimiter */
      if (!first_field || recurse) {
         // a NUL delimiter appended nothing to the sge_dstring buffer
         if (field_delimiter != '\0') {
            field_buffer.push_back(field_delimiter);
         }
      }

      /* if show_field_names, output field name */
      if (show_field_names && (name != nullptr)) {
         field_name_written = true;

         /* if record_start_end_newline indent three spaces */
         if (record_start_end_newline) {
            field_name.append("   ");
         }

         /* respect alignment */
         if (fields[i].width > 0) {
            ocs::uti::sprintf_append(field_name, "%-*s", fields[0].width, name);
         } else {
            field_name.append(name);
         }
         field_buffer.append(field_name);

         /* output name-value delimiter */
         if (name_value_delimiter != '\0') {
            field_buffer.push_back(name_value_delimiter);
         } else {
            field_buffer.push_back(' ');
         }
      }

      /* output value */
      if (fields[i].write_func != nullptr) {
         const int written = fields[i].write_func(object.raw(), nm, field_buffer, answer_list);
         if (written == OCS_SPOOL_WRITE_FAILED) {
            // CS-3229: an error, not an empty field; the writer gave the reason, this names the field
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_FLATFILE_CANNOTWRITEFIELD_S,
                                    (name != nullptr) ? name : ocs::tom::field_name(nm));
            ret = false;
            break;
         }
         if (written == OCS_SPOOL_WRITE_EMPTY && !show_empty_fields) {
            continue;
         }
      } else if (ocs_spool_row_is_list(fields[i])) {
         const spool_flatfile_instr *sub_instr = nullptr;
         const bool recurse_field = (instr->recursion_info.recursion_field
                                       == nm) ? true : false;
         const spooling_field *sub_fields = nullptr;
         
         sub_instr = instr;
         sub_fields = fields;
         if (!recurse_field) {
            sub_instr = (spool_flatfile_instr *)fields[i].clientdata;

            /* if no field specific sub_instr exists, use default from inst */
            if (sub_instr == nullptr) {
               sub_instr = instr->sub_instr;
            }

            sub_fields = fields[i].sub_fields;
         }

         if (sub_instr == nullptr || sub_fields == nullptr) {
            if (sub_instr != nullptr && sub_instr->show_empty_fields) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_WARNING, 
                                       MSG_DONTKNOWHOWTOSPOOLSUBLIST_SS,
                                       ocs::tom::field_name(nm), __func__);
               field_buffer.append(NONE_STR);
            } else {
               continue;
            }
         } else {
            const ocs::tom::ConstRawList sub_list = ocs_spool_row_get_list(fields[i], object);

            /* Bugfix: Issuezilla #1137
             * If a list field has no name and no value, it should be ignored
             * altogether.  I'm using this funny "if" arrangement to get the
             * desired effect with the minimum amount of overhead. */
            if (sub_list.empty()) {   // an empty handle as well
               if (name != nullptr) {
                  if (sub_instr->show_empty_fields) {
                     field_buffer.append(NONE_STR);
                  } else {
                     continue;
                  }
               }
            } else if (!spool_flatfile_write_list_fields(answer_list, sub_list, field_buffer, sub_instr, sub_fields,
                                                         recurse_field,
                                                         field_name_written ? field_name.c_str() : nullptr)) {
               // CS-3229: the messages are in the answer list; the sublist was left out before and the object
               // written without it
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_FLATFILE_CANNOTWRITEFIELD_S,
                                       (name != nullptr) ? name : ocs::tom::field_name(nm));
               ret = false;
               break;
            }
         }
      } else {
         value.clear();
         if (!ocs_spool_row_append(value, fields[i], object, answer_list)) {
            // CS-3167: the field has no text form (a list, an object or a reference field), it is left out
            // without a message; the error cases of ocs_spool_append_value() (an empty element, a field the
            // element does not hold) cannot occur here, the element was tested to hold the field above
            continue;
         }
         if (!show_empty_fields && !strcasecmp(value.c_str(), NONE_STR)) {
            continue;
         } else if (align_data && (fields[i + 1].nm != NoName)) {
            /* If asked to align the data and this isn't the last field, pad with
             * spaces. Testing for i+1 is always valid because the last element
             * is NoName, and we can't get to here if the current element is
             * NoName, i.e. we're at the last element. */
            ocs::uti::sprintf_append(field_buffer, "%-*s", fields[i].width, value.c_str());
         } else {
            field_buffer.append(value);
         }
      }
      buffer.append(field_buffer);

      first_field = false;
   }

   DRETURN(ret);
}

/**
 * @brief Write the elements of a list
 *
 * Writes each element with spool_flatfile_write_object_fields(), framed by the
 * record delimiters of @p instr. For the share tree's recursion field only the
 * id field of each element is written first, then every element in full.
 *
 * @param answer_list receives the messages
 * @param list the list to write, maybe empty (an error)
 * @param buffer receives the text, appended; cleared on an error
 * @param instr the layout of the list
 * @param fields the rows of the elements, terminated by a `NoName` row
 * @param recurse the list is the share tree's recursion field
 * @param list_name the name written before every record but the first if
 *                  #spool_flatfile_instr::ignore_list_name is set, or nullptr
 * @return true on success, false if a pointer argument is nullptr or an element could not be written
 */
static bool
spool_flatfile_write_list_fields(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::ConstRawList list,
                                 std::string &buffer,
                                 const spool_flatfile_instr *instr,
                                 const spooling_field *fields, bool recurse, const char *list_name) {
   DENTER(FLATFILE_LAYER);

   bool first = true;
   bool first_start = true;
   const spooling_field *my_fields = fields;
   bool ret = true;

   bool field_delimiter;
   bool record_delimiter;
   bool record_start;
   bool record_end;
   bool ignore_list_name;
   bool record_start_end_newline;

   SGE_CHECK_POINTER_FALSE(list.raw(), answer_list);
   SGE_CHECK_POINTER_FALSE(instr, answer_list);

   field_delimiter = (instr->field_delimiter == '\0')? false: true;
   record_delimiter = (instr->record_delimiter == '\0')? false: true;
   record_start = (instr->record_start == '\0')? false: true;
   record_end = (instr->record_end == '\0')? false: true;
   ignore_list_name = instr->ignore_list_name;
   record_start_end_newline = instr->record_start_end_newline;
  
   /* If recursion is enabled, only write out a single id field for each element
    * in the list.  Then recursively write out the entire element. */
   std::vector<spooling_field> recursion_fields;
   if (recurse) {
      recursion_fields = get_recursion_field_list(instr);
      my_fields = recursion_fields.data();
   }

   for (const ocs::tom::ConstRawElement ep : list) {
      /* from second record on write record delimiter */
      if (!first) {
         if (ignore_list_name && list_name != nullptr) {
            buffer.append(list_name);
            if (field_delimiter) {
               buffer.push_back(instr->field_delimiter);
            }
         }
         if (record_delimiter) {
            buffer.push_back(instr->record_delimiter);
         }
      } else {
         first = false;
      }

      /* if record_start, output record_start */
      if (record_start) {
         if (record_start_end_newline && !first_start) {
            buffer.push_back('\n');
         } else {
            first_start = false;
         }

         buffer.push_back(instr->record_start);

         if (record_start_end_newline) {
            buffer.push_back('\n');
         }
      }
         
      if (!spool_flatfile_write_object_fields(answer_list, ep, buffer, instr, my_fields, false, false)) {
         buffer.clear();
         ret = false;
         // CS-3229: the rest of the list was appended to the freed buffer before
         break;
      } else if (record_end) {
         /* if record_end, output record end, else record_delimiter */
         buffer.push_back(instr->record_end);
      }
   }

   /* Recursively write out the sub objects. */
   if (recurse) {

      if (ret && instr->recursion_info.recursion_field != NoName) {
         for (const ocs::tom::ConstRawElement ep : list) {
            if (!spool_flatfile_write_object_fields(answer_list, ep, buffer, instr, fields, true, false)) {
               buffer.clear();
               ret = false;
               break;
            }
         }
      }
   }
   
   DRETURN(ret);
}

/* The flex scanner is generated into sge_spooling_flatfile_scanner.cc, and that
 * file is CHECKED IN - flex does not run during the build (its CMakeLists only
 * mentions flex to silence the warnings of the generated code). Adding an entry
 * point to the .l would therefore compile nothing and change nothing, which is
 * why this one is declared here instead of there: flex already emits it,
 * renamed by its "spool_" prefix.
 *
 * Deliberately not extern "C": the generated scanner is a C++ translation unit,
 * so both sides mangle these names the same way.
 */
struct yy_buffer_state;
struct yy_buffer_state *spool__scan_string(const char *str);

namespace {
   /** @brief Point the scanner at a string instead of a file
    *
    * The mirror of spool_scanner_initialize(), and it exists for the mirror of
    * the reason the writer has SP_DEST_STREAM: a stored procedure runs inside
    * qmaster and has the object's text in memory, not in a file. The writer got
    * its buffer destination so the procedure views could render without one;
    * this is the same need in the reading direction, for a procedure that
    * modifies (CS-2822).
    *
    * The buffer spool__scan_string() makes is released by
    * spool_scanner_shutdown(), together with any other buffer the scanner holds,
    * so a string read needs no cleanup of its own (CS-3241).
    *
    * @warning NOT THREAD SAFE. The scanner state is global; a second read running
    *          at the same time frees and overwrites this one's buffer. Callers in
    *          qmaster must hold LOCK_GLOBAL/LOCK_WRITE - see the warning above
    *          spool_flatfile_read_object() in sge_flatfile.h.
    *
    * @param content the text to parse, NUL terminated
    * @return the first token, or #SPFT_ERROR_NO_MEMORY when no buffer was made
    */
   int scanner_initialize_string(const char *content) {
      spool_line = 1;
      spool_return_whitespace = 0;
      spool_finish_line = 0;
      if (spool__scan_string(content) == nullptr) {
         return SPFT_ERROR_NO_MEMORY;
      }
      return spool_lex();
   }
}

/**
 * @brief Report a JSON spool file or input without any content (CS-3483)
 *
 * A text of white space only counts as empty, too.
 *
 * @param[out] answer_list receives the error
 * @param[in]  filepath    the file that was read, nullptr when the caller handed in an open file only
 */
static void
ocs_spool_json_empty_input(ocs::tom::ListPtr<ocs::tom::AN> *const answer_list, const char *const filepath) {
   answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_FLATFILE_EMPTYJSON_S,
                           filepath != nullptr ? filepath : "-");
}

/**
 * @brief Read an object from file / stream
 *
 * Read an object of type `descr` from the stream `file` or a file described
 * by `filepath`.
 * `fields_in` names the fields that can be contained in the input.
 * The fields actually read are stored in `fields_out`.
 * `format` and `instr` describe the data format to expect.
 *
 * @param answer_list to report any errors
 * @param descr object type to read
 * @param root the element the read object is a child of, or nullptr at the
 *             top level - only the share tree passes anything here
 * @param fields_in fields that can be contained in the input
 * @param fields_out receives the fields actually read, terminated by `NoName`
 * @param parse_values convert each value to its attribute type; when false
 *                     the values are kept as the strings they were read as
 * @param instr spooling instruction
 * @param format spooling format
 * @param file filehandle to read from
 * @param filepath if `file` == nullptr, `filepath` is opened
 * @param content if not nullptr, the text to read instead of a file
 *
 * @return on success the read object, else nullptr; an empty JSON input is an error (CS-3483)
 *
 * The input may hold a key of a unique field twice, written by an earlier
 * version or typed by a user. The debug checks for duplicate keys are
 * suspended while it is read; the caller verifies the object (N-H-18).
 *
 * @see #spool_flatfile_write_object, #spool_flatfile_read_list
 */
ocs::tom::ElementData *
spool_flatfile_read_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                           ocs::tom::ElementData *root, const spooling_field *fields_in, int fields_out[],
                           bool parse_values, const spool_flatfile_instr *instr, const spool_flatfile_format format,
                           FILE *file, const char *filepath, const char *content) {
   DENTER(FLATFILE_LAYER);

   const ocs::tom::UniqueCheckSuspension suspension;
   bool file_opened = false;
   int token;
   ocs::tom::RawElementPtr object;
   const spooling_field *fields = fields_in;
   spooling_field *my_fields = nullptr;

   SGE_CHECK_POINTER_NULL(descr, answer_list);
   SGE_CHECK_POINTER_NULL(instr, answer_list);

   /* if no file handle and no text is passed, try to open file for reading */
   if (file == nullptr && content == nullptr) {
      SGE_CHECK_POINTER_NULL(filepath, answer_list);

      if (sge_is_file(filepath) == 0) {
         answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_ERROROPENINGFILEFORREADING_SS,
                                 filepath, ocs_strerror(errno));
         DRETURN(nullptr);
      }

      file = fopen(filepath, "r");
      if (file == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_ERROROPENINGFILEFORREADING_SS,
                                 filepath, ocs_strerror(errno));
         DRETURN(nullptr);
      }
      file_opened = true;
   }

   /* CS-2313a: JSON input is parsed by libspooljson, not the flatfile scanner. */
   if (format == SP_FORM_JSON) {
      if (fields == nullptr) {
         my_fields = spool_get_fields_to_spool(answer_list, descr, instr->spool_instr);
         if (my_fields == nullptr) {
            if (file_opened) {
               fclose(file);
            }
            DRETURN(nullptr);
         }
         fields = my_fields;
      }

      if (content != nullptr) {
         // already in memory, nothing to read
         object = spool_json_read_object(answer_list, descr, fields, fields_out, content);
      } else {
         std::string json;
         bool json_read = false;
         char chunk[4097];
         size_t n;
         while ((n = fread(chunk, 1, sizeof(chunk) - 1, file)) > 0) {
            chunk[n] = '\0';
            json += chunk;   // up to a NUL in the data, as sge_dstring_append() did
            json_read = true;
         }
         // CS-3483: an empty file was passed on as nullptr, which the JSON parser dereferenced -> an empty file, or
         // one of white space only, is an error that names the file
         if (json_read && json.find_first_not_of(" \t\r\n") != std::string::npos) {
            object = spool_json_read_object(answer_list, descr, fields, fields_out, json.c_str());
         } else {
            ocs_spool_json_empty_input(answer_list, filepath);
         }
      }
      if (my_fields != nullptr) {
         spool_free_spooling_fields(my_fields);
      }
      if (file_opened) {
         fclose(file);
      }
      DRETURN(object.release());
   }

   /* initialize scanner, from the text when one was handed in */
   token = (content != nullptr) ? scanner_initialize_string(content)
                                : spool_scanner_initialize(file);

   if (token == SPFT_ERROR_NO_MEMORY) {
      /* messages generated in spool_get_fields_to_spool */
      spool_scanner_shutdown();
      answer_list_add_sprintf(answer_list, STATUS_EDISK,
                              ANSWER_QUALITY_ERROR, 
                              MSG_GDI_OUTOFMEMORY);
      if (file_opened) {
         FCLOSE(file);
      }
      DRETURN(nullptr);
   }

   /* if no fields are passed, retrieve them from instructions */
   if (fields == nullptr) {
      my_fields = spool_get_fields_to_spool(answer_list, descr, 
                                         instr->spool_instr);
      if (my_fields == nullptr) {
         /* messages generated in spool_get_fields_to_spool */
         spool_scanner_shutdown();
         if (file_opened) {
            FCLOSE(file);
         }
         DRETURN(nullptr);
      }

      fields = my_fields;
   }

   object = _spool_flatfile_read_object(answer_list, descr, root, instr, 
                                        fields, fields_out, &token, nullptr,
                                        parse_values);
   if (!object) {
      /* The object can come from a string rather than a file - that is how the
       * qconf write procedure parses the text an editor sent (CS-2823). There is
       * no path to name then, and the file variant printed "(null)". */
      if (filepath != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_FLATFILE_ERROR_READINGFILE_S,
                                 filepath);
      } else {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                 ANSWER_QUALITY_ERROR,
                                 SFNMAX, MSG_FLATFILE_ERROR_READINGTEXT);
      }
   }
   spool_scanner_shutdown();

   /* if we opened the file, we also have to close it */
   if (file_opened) {
      FCLOSE(file);
   }

   /* if we created our own fields */
   if (my_fields != nullptr) {
      my_fields = spool_free_spooling_fields(my_fields);
   }

   DRETURN(object.release());
FCLOSE_ERROR:
   DRETURN(nullptr);   // object frees the element
}

/**
 * @brief Read one object from the current scanner input.
 *
 * The object is discarded if reading it produced an error. Only the errors of
 * this read count: the caller's answer list may already hold errors of earlier
 * reads, e.g. spool_read_list() passes one list for all files of a spool
 * directory. Judging by that whole list made one broken file discard every
 * intact object read after it.
 *
 * @param answer_list receives the messages of this read, may be nullptr
 * @param descr       descriptor of the object to read
 * @param root        root element for sub-objects, nullptr for a new object
 * @param instr       the spooling instructions
 * @param fields      the fields to read
 * @param fields_out  receives the fields read, nullptr if not needed
 * @param token       the current scanner token, advanced while reading
 * @param end_token   characters ending the object, nullptr for none
 * @param parse_values whether to parse the attribute values
 * @return the owner of the object, empty if it could not be read
 */
static ocs::tom::RawElementPtr
_spool_flatfile_read_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                            const ocs::tom::RawElement root, const spool_flatfile_instr *instr,
                            const spooling_field *fields, int fields_out[], int *token, const char *end_token,
                            bool parse_values) {
   ocs::tom::RawElementPtr object;
   ocs::tom::ListPtr<ocs::tom::AN> read_answer_list;

   /* BUGFIX: Issuezilla #732
    * If we're not given a fields_out array, create one for internal use. */
   std::vector<int> own_fields_out;
   int *my_fields_out = fields_out;
   if (fields_out == nullptr) {
      own_fields_out.assign(spool_get_number_of_fields(fields) + 1, NoName);
      my_fields_out = own_fields_out.data();
   }

   _spool_flatfile_read_live_object(&read_answer_list, nullptr, &object, descr, root, instr,
                                    fields, my_fields_out, token, end_token,
                                    parse_values);

   if (answer_list_has_error(&read_answer_list)) {
      object.reset();
   }
   answer_list_append_list(answer_list, &read_answer_list);
   read_answer_list.reset();

   return object;
}

namespace {
   /** @brief The share tree nodes read after the root, not yet attached to their parent (CS-3727) */
   struct OcsTreeNodes {
      uint32_t root_id{0};                               ///< the id of the root node
      std::vector<ocs::tom::RawElementPtr> nodes;        ///< the nodes in file order; empty once attached
      std::unordered_map<uint32_t, size_t> index;        ///< node id -> position in #nodes
   };
}

/**
 * @brief Replace the id-only child entries of a share tree node by the nodes they name, for its whole subtree
 *
 * A child entry names a node by its id. The node is taken out of @p tree and moved into the child list, so a
 * node named a second time - by another parent, by itself or by a node of its own subtree - is found taken and
 * rejected; that also rules out a cycle.
 *
 * @param answer_list receives the messages
 * @param node the node whose child list is resolved
 * @param children_row the row of the share tree's recursion field
 * @param id_nm the field holding the node id
 * @param tree the nodes not yet attached
 * @return true if the subtree was attached; false after an error was added to @p answer_list
 */
static bool
ocs_spool_link_tree_node(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::RawElement node,
                         const spooling_field &children_row, const int id_nm, OcsTreeNodes &tree) {
   DENTER(FLATFILE_LAYER);

   const ocs::tom::ConstRawList ids = ocs_spool_row_get_list(children_row, node);
   if (ids.empty()) {
      DRETURN(true);
   }

   ocs::tom::RawListPtr children;
   try {
      children = ocs::tom::create_raw_list(ocs_spool_row_sub_descr(children_row));
   } catch (const ocs::tom::ListCoreError &) {
      // no memory: reported by the empty result below
   }
   if (!children) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_ERRORCREATINGOBJECT);
      DRETURN(false);
   }

   for (const ocs::tom::ConstRawElement ep : ids) {
      const uint32_t child_id = ep.get<uint32_t>(id_nm);
      const auto it = tree.index.find(child_id);
      if (it == tree.index.end()) {
         if (child_id == tree.root_id) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_FLATFILE_STREE_ROOTASCHILD_U, child_id);
         } else {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_FLATFILE_STREE_UNKNOWNCHILD_UU, node.get<uint32_t>(id_nm), child_id);
         }
         DRETURN(false);
      }
      ocs::tom::RawElementPtr &child = tree.nodes[it->second];
      if (!child) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_FLATFILE_STREE_TWOPARENTS_U, child_id);
         DRETURN(false);
      }
      children.get().push_back(std::move(child));
   }

   // the id-only entries are freed when the element takes the resolved list
   const ocs::tom::RawList linked = children.get();
   ocs_spool_row_set_list(children_row, node, std::move(children));

   for (const ocs::tom::RawElement child : linked) {
      if (!ocs_spool_link_tree_node(answer_list, child, children_row, id_nm, tree)) {
         DRETURN(false);
      }
   }

   DRETURN(true);
}

/**
 * @brief Read the share tree nodes that follow the root record and attach each one to the node naming it
 *
 * sge_share_tree(5) gives every node an id and names the children of a node by these ids in childnodes, so the
 * order of the records carries no meaning (CS-3727). The records after the root are read one by one without
 * descending, up to the end of the input or of the object; then the child entries are resolved from the root on
 * (ocs_spool_link_tree_node()). Every node but the root has to be named exactly once by a node of the tree.
 *
 * @param answer_list receives the messages
 * @param root the root node, its record read, its child list holding the id-only entries (or none)
 * @param descr the descriptor of a node
 * @param instr the layout, the share tree's
 * @param fields the rows that may occur, terminated by a `NoName` row
 * @param children_row the row of the recursion field in @p fields
 * @param token the current scanner token, advanced while reading
 * @param end_token characters ending the object, nullptr for none
 * @param parse_values whether to parse the attribute values
 * @return true if every node was read and attached; false after an error was added to @p answer_list
 */
static bool
ocs_spool_read_tree_nodes(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::RawElement root,
                          const ocs::tom::FieldDescr *descr, const spool_flatfile_instr *instr,
                          const spooling_field *fields, const spooling_field &children_row, int *token,
                          const char *end_token, bool parse_values) {
   DENTER(FLATFILE_LAYER);

   const int id_nm = instr->recursion_info.id_field;
   OcsTreeNodes tree;
   tree.root_id = root.get<uint32_t>(id_nm);

   while (*token != 0 && !(is_delimiter(*token) && check_end_token(end_token, *spool_text))) {
      // only the errors of this record decide whether a node was read or the input has ended
      ocs::tom::ListPtr<ocs::tom::AN> node_answer_list;
      ocs::tom::RawElementPtr node = _spool_flatfile_read_object(&node_answer_list, descr, root, instr, fields,
                                                                 nullptr, token, end_token, parse_values);
      const bool error = answer_list_has_error(&node_answer_list);
      answer_list_append_list(answer_list, &node_answer_list);
      if (error) {
         DRETURN(false);
      }
      if (!node) {
         break;
      }

      const uint32_t id = node.get().get<uint32_t>(id_nm);
      if (id == tree.root_id || !tree.index.emplace(id, tree.nodes.size()).second) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_FLATFILE_STREE_DUPLICATEID_U, id);
         DRETURN(false);
      }
      tree.nodes.push_back(std::move(node));
   }

   if (!ocs_spool_link_tree_node(answer_list, root, children_row, id_nm, tree)) {
      DRETURN(false);
   }

   for (const auto &node : tree.nodes) {
      if (node) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_FLATFILE_STREE_UNREACHABLE_U, node.get().get<uint32_t>(id_nm));
         DRETURN(false);
      }
   }

   DRETURN(true);
}

/**
 * @brief Read the fields of one object from the current scanner input into an element
 *
 * Creates the element into @p created when @p object is empty, before the
 * first field is read. The type dependent parts - list or value, the check of
 * an unsigned value, the sub-type of a list and storing it - come from the
 * record of a row (see ocs_spool_row_is_list() and its siblings); a value is
 * converted by ocs_spool_parse_value() through the row's record or by the
 * row's read callback.
 *
 * @param answer_list receives the messages
 * @param object the element to fill, an element of a list read before; empty to create one
 * @param created receives the element created when @p object is empty; nullptr only with an element in
 *                @p object
 * @param descr the descriptor of the element
 * @param root the root of a share tree while its children are read, else nullptr
 * @param instr the layout
 * @param fields the rows that may occur, terminated by a `NoName` row
 * @param fields_out receives the fields read, nullptr if not needed
 * @param token the current scanner token, advanced while reading
 * @param end_token characters ending the object, nullptr for none
 * @param parse_values whether to parse the attribute values
 */
static void
_spool_flatfile_read_live_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::RawElement object,
                                 ocs::tom::RawElementPtr *created, const ocs::tom::FieldDescr *descr,
                                 const ocs::tom::RawElement root, const spool_flatfile_instr *instr,
                                 const spooling_field *fields, int fields_out[], int *token, const char *end_token,
                                 bool parse_values) {
   DENTER(FLATFILE_LAYER);

   int field_index = -1;

   // the value of the current field, reused for every field of the object
   std::string buffer;
   // the sge_dstring buffer this replaces gave nullptr instead of "" until a first value of the object was appended
   // to it; the value callbacks get the same text as before
   bool buffer_written = false;
   bool stop = false;

FF_DEBUG("reading object");

   while (*token != 0 && !stop) {
      int nm = NoName;
      bool is_list;
      bool field_end  = false;
      bool record_end = false;
      bool field_has_name = false;
        
FF_DEBUG("reading field");

      /* check for list end condition */
      if (is_delimiter(*token) && check_end_token(end_token, *spool_text)) {
FF_DEBUG("detected end_token");
         stop = true;
         continue;
      }

      /* skip newlines */
      while (*token == SPFT_NEWLINE) {
FF_DEBUG("skip newline");
         /* DT: TODO: There is a potential problem here that just hasn't come up
          * yet.  If an object type with a nullptr field name were to disable value
          * parsing, it wouldn't work because the field name is always expected
          * to be a WORD.  Therefore, with a nullptr field name value parsing is
          * always assumed to be false.
          * To fix this, we would need to allow text to be pushed back onto the
          * spool_text so that we could read the name as a WORD, and if it turns
          * out to be a field with a nullptr name with value parsing disabled we
          * could push the WORD back onto the spool_text and read it again with
          * value parsing disabled. */
         *token = spool_lex();
      }

      /* check for eof */
      if (*token == 0) {
FF_DEBUG("eof detected");
         continue;
      }

      if (!object) {
         try {
            *created = ocs::tom::create_raw_elem(descr);
         } catch (const ocs::tom::ListCoreError &) {
            // no memory: reported as lCreateElem() reported it, by an empty result
         }
         if (!*created) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_ERRORCREATINGOBJECT);
            stop = true;
            continue;
         }
         object = created->get();
      }

      /* read field name from file or from field list */
      if (instr->show_field_names) {
         /* read field name from file */
FF_DEBUG("read field name");
         if (*token != SPFT_WORD) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_PARSINGOBJECTNOATTRIBUTE_D,
                                    spool_line);
            stop = true;
            continue;
         }
   
         /* search field name in field array */
         for (field_index = 0; fields[field_index].nm != NoName; field_index++) {
            if (sge_strnullcmp(spool_text, fields[field_index].name) == 0) {
               nm = fields[field_index].nm;
               break;
            }
         }

         /* Not found -> Search for a nameless field in the field array */
         if (nm == NoName) {
            field_has_name = false;
            
            for (field_index = 0; fields[field_index].nm != NoName; field_index++) {
               if (fields[field_index].name == nullptr) {
                  nm = fields[field_index].nm;
                  break;
               }
            }
            
            /* not found -> error */
            if (nm == NoName) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_UNKNOWNATTRIBUTENAME_S, spool_text);
               stop = true;
               continue;
            }
         } else {
            field_has_name = true;
         }

         if (field_has_name) {
            if (isspace(instr->name_value_delimiter)) {
FF_DEBUG("return whitespace");
               spool_return_whitespace = true;
            }
            *token = spool_lex();
            spool_return_whitespace = false;

            /* do we have a special delimiter between attrib name and value? */
            if (instr->name_value_delimiter != '\0') {
FF_DEBUG("read name_value_delimiter");
               if (!is_delimiter(*token) || 
                   *spool_text != instr->name_value_delimiter) {
                  answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                          ANSWER_QUALITY_ERROR,
                                          MSG_PARSINGOBJECTNAMEVALUESEP_SD,
                                          output_delimiter(instr->name_value_delimiter).c_str(),
                                          spool_line);
                  stop = true;
                  continue;
               }

               if (!parse_values) {
                  spool_finish_line = 1;
               }

               *token = spool_lex();
               spool_finish_line = 0;
            }
         }
      } else {
FF_DEBUG("eval next field");
         /* get next field from field array */   
         /* field_index starts at -1 so that this works on the first pass */
         nm = fields[++field_index].nm;

         /* last field reached */
         if (nm == NoName) {
            stop = true;
            continue;
         }
      }

FF_DEBUG(ocs::tom::field_name(nm));

      /* check if nm is an attribute of current object type */
      if (ocs::tom::present_pos(descr, nm) < 0) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIBUTENOTINOBJECT_S,
                                 (fields[field_index].name != nullptr) ?
                                 fields[field_index].name : ocs::tom::field_name(nm));
         stop = true;
         continue;
      }

      /* if list of read fields is requested in fields_out, store this info */
      if (fields_out != nullptr) {
         /* BUGFIX: Issuezilla #732
          * If add_nm_to_set returns -1, it means that the field already exists
          * in the field list.  In this case, return an error. */
         if (add_nm_to_set(fields_out, nm) == -1) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_FLATFILE_DUPLICATEATTRIB_S,
                                    (fields[field_index].name != nullptr) ?
                                    fields[field_index].name : ocs::tom::field_name(nm));
            stop = true;
            continue;
         }
      }

      is_list = ocs_spool_row_is_list(fields[field_index]);

      /* now read the data */
      if (!is_list || (fields[field_index].read_func != nullptr)) {
         bool found_value = false;
         /* Depth of unmatched '[' seen so far in the current value.
          * When > 0 we are inside a bracketed sub-block and must NOT stop
          * on field_delimiter / record_delimiter / end_token — those
          * characters are payload while inside brackets. This keeps
          * grammars like the RSMAP per-instance characteristics
          *   gpu=2(gpu0[device=/dev/nvidia0;memory=80G] ...)
          * whole across the flat-capture, without requiring the read_func
          * to reach back into the tokenizer. See CS-1338. */
         int bracket_depth = 0;

         /* read field data and append until field/record end */
         buffer.clear();
         spool_return_whitespace = true;

         while (*token != 0 && !field_end && !record_end) {
FF_DEBUG("reading value");
            if (is_delimiter(*token)) {
               /* Track bracket nesting so we can suppress the sub-SFI
                * stop-conditions while inside a bracketed sub-block. The
                * external end_token (typically the outer field boundary
                * like '\n') is always honoured so a malformed value with
                * an unclosed '[' cannot swallow the rest of the file. */
               if (*spool_text == '[') {
                  ++bracket_depth;
               } else if (*spool_text == ']' && bracket_depth > 0) {
                  --bracket_depth;
               }
               if (bracket_depth == 0) {
                  /* check for field end */
                  if (*spool_text == instr->field_delimiter) {
FF_DEBUG("detected field_delimiter");
                     field_end = true;
                     continue;
                  }
                  /* check for record end */
                  if (*spool_text == instr->record_end) {
FF_DEBUG("detected record_end");
                     record_end = true;
                     continue;
                  }
                  /* check for record end */
                  if (*spool_text == instr->record_delimiter) {
FF_DEBUG("detected record_delimiter");
                     record_end = true;
                     continue;
                  }
               }
               /* External end condition (e.g. outer field's newline) —
                * always honoured, even inside brackets. One exception:
                * end_token is composed by get_end_token appending the
                * current scope's record_delimiter (e.g. ',' for
                * qconf_sub_name_value_comma_sfi), so a match on that
                * particular char inside brackets would defeat the
                * bracket-depth suppression above. Skip it explicitly. */
               if (check_end_token(end_token, *spool_text) &&
                   (bracket_depth == 0 ||
                    *spool_text != instr->record_delimiter)) {
FF_DEBUG("detected end_token");
                  record_end = true;
                  continue;
               }
               /* if it's a space that doesn't have a special meaning,
                * ignore it */
               if (!found_value && (*spool_text == ' ')) {
                  *token = spool_lex();
               }
            }

            /* store data */
            if (spool_text != nullptr) {
               buffer += spool_text;
               buffer_written = true;
            }
            found_value = true;

            *token = spool_lex();
         }
         spool_return_whitespace = false;
         const char *value = buffer_written ? buffer.c_str() : nullptr;

         if (fields[field_index].read_func == nullptr) {
                        
            if (ocs_spool_row_is_uint32(fields[field_index])) {
               // CS-3484: a field has no text at all (nullptr) when it is empty and no field before it in this
               // object collected text, e.g. the first field "id " at the end of a file, and strtod() dereferenced the
               // null pointer -> such a field is reported as having no value
               if (value == nullptr) {
                  answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_FLATFILE_NOVALUE_S,
                                          fields[field_index].name);
                  stop = true;
                  continue;
               }
               char *end_ptr = nullptr;
               const double dbl_value = strtod(value, &end_ptr);
               if (dbl_value < 0) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_MUST_BE_POSITIVE_VALUE_S,
                                       fields[field_index].name);
                  DRETURN_VOID;
               }
            }
            if (!ocs_spool_parse_value(*fields[field_index].ops, object, answer_list, value)) {
               stop = true;
               continue;
            }
         } else {
            if (fields[field_index].read_func(object, nm, value, answer_list) == 0) {
               stop = true;
               continue;
            }
         }
      } else { /* a list */
         const ocs::tom::FieldDescr *sub_descr;

FF_DEBUG("reading list");
         /* check for empty sublist */
         if (*token == SPFT_WORD && 
             sge_strnullcasecmp(spool_text, NONE_STR) == 0) {
FF_DEBUG("empty list");
            *token = spool_lex();

            if (instr->recursion_info.recursion_field == nm) {
               // CS-3727: for the root, read the nodes that follow; none may be there
               if (!root && !ocs_spool_read_tree_nodes(answer_list, object, descr, instr, fields,
                                                       fields[field_index], token, end_token, parse_values)) {
                  stop = true;
                  continue;
               }
               record_end = true;
            }
            /* check for field end - we have to skip it later */
            else if (is_delimiter(*token) &&
                     (*spool_text == instr->field_delimiter)) {
               field_end = true;
            }
         } else {
            /* parse sublist - do we have necessary info */
            const spool_flatfile_instr *sub_instr = (spool_flatfile_instr *)fields[field_index].clientdata;
            /* if no field specific instr exists, take default sub_instr */
            if (sub_instr == nullptr) {
               sub_instr = instr->sub_instr;
            }
            
            if (sub_instr == nullptr ||
               fields[field_index].sub_fields == nullptr) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_DONTKNOWHOWTOHANDLELIST_S, 
                                       ocs::tom::field_name(nm));
               stop = true;
               continue;
            }

            /* get / check type of sublist */
            sub_descr = ocs_spool_row_sub_descr(fields[field_index]);
            if (sub_descr == nullptr)  {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_UNKNOWNOBJECTTYPEFOR_SS,
                                       ocs::tom::field_name(nm), __func__);
               stop = true;
               continue;
            }

            /* read sublist */
            {
               const auto new_end_token = get_end_token(end_token, instr->field_delimiter);
               /* We're passing in nullptr for the fields_out parameter
                * because we don't care about the fields read from sub
                * lists. */
               ocs::tom::RawListPtr list = _spool_flatfile_read_list(answer_list, sub_descr,
                                                                     sub_instr,
                                                                     fields[field_index].sub_fields,
                                                                     nullptr, token,
                                                                     new_end_token.c_str(), parse_values,
                                                                     fields[field_index].name);
               ocs_spool_row_set_list(fields[field_index], object, std::move(list));

               if (instr->recursion_info.recursion_field == nm) {
                  if (instr->field_delimiter != '\0') {
                     if (!is_delimiter(*token) &&
                         *spool_text != instr->field_delimiter) {
                        answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_PARSINGOBJECTUNKNOWNTRAILER_DS,
                                       spool_line,
                                       token == 0 ? "<EOF>" : spool_text);
                        stop = true;
                        continue;
                     }
FF_DEBUG("skipping field delimiter");
                     *token = spool_lex();
                  }

                  /* CS-3727: the list holds the ids of the children. The records were read in file order
                   * before, the next one taken as the first child, so a file not in depth-first pre-order built
                   * a different tree. For the root, every node that follows is read and attached by its id;
                   * a node's own record ends with its child list. */
                  if (!root && !ocs_spool_read_tree_nodes(answer_list, object, descr, instr, fields,
                                                          fields[field_index], token, end_token, parse_values)) {
                     stop = true;
                     continue;
                  }

                  record_end = true;
               }
            }
         }
      }
FF_DEBUG("after parsing value");

      /* check for eof */
      if (*token == 0) {
FF_DEBUG("eof detected");
         continue;
      }

      /* check for record_end while parsing value */
      if (record_end) {
         stop = true;
         continue;
      }

      /* check for record end */
      if (instr->record_end != '\0') {
         if (is_delimiter(*token) && *spool_text == instr->record_end) {
FF_DEBUG("detected record_end");
            stop = true;
            continue;
         }
      }

      /* check for record delimiter */
      if (instr->record_delimiter != '\0') {
         if (is_delimiter(*token) && *spool_text == instr->record_delimiter) {
FF_DEBUG("detected record_delimiter");
            stop = true;
            continue;
         }
      }

      /* if a field end has been detected while parsing a value, skip it 
       * else check for field end.
       */
      if (field_end) {
FF_DEBUG("skipping field delimiter");
         if (!field_has_name && !parse_values) {
            spool_finish_line = 1;
         }

         *token = spool_lex();
         
         spool_finish_line = 0;
      } else {
         if (instr->field_delimiter != '\0') {
            if (!is_delimiter(*token) &&
                *spool_text != instr->field_delimiter) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_PARSINGOBJECTUNKNOWNTRAILER_DS,
                                       spool_line,
                                       token == 0 ? "<EOF>" : spool_text);
               stop = true;
               continue;
            }
FF_DEBUG("skipping field delimiter");
            if (!field_has_name && !parse_values) {
               spool_finish_line = 1;
            }

            *token = spool_lex();

            spool_finish_line = 0;
         }
      }
   } /* while */

FF_DEBUG("after parsing object");

   DRETURN_VOID;
}

/**
 * @brief Read a list from file / stream
 *
 * Read a list of type `descr` from the stream `file` or a file described
 * by `filepath`.
 * `fields_in` names the fields that can be contained in the input.
 * The fields actually read are stored in `fields_out`.
 * `format` and `instr` describe the data format to expect.
 *
 * @param answer_list to report any errors
 * @param descr list type
 * @param fields_in fields that can be contained in the input
 * @param fields_out receives the fields actually read, terminated by `NoName`
 * @param parse_values convert each value to its attribute type; when false
 *                     the values are kept as the strings they were read as
 * @param instr spooling instructions
 * @param format data format
 * @param file file to read or nullptr if `filepath` shall be opened
 * @param filepath file to open if `file` == nullptr
 * @param content if not nullptr, the text to read instead of a file
 *
 * @return the list read on success, else nullptr; an empty JSON input is an error (CS-3483)
 *
 * The input may hold a key of a unique field twice, written by an earlier
 * version or typed by a user. The debug checks for duplicate keys are
 * suspended while it is read; the caller verifies the list (N-H-18).
 *
 * @see #spool_flatfile_write_list, #spool_flatfile_read_object
 */
ocs::tom::ListData *
spool_flatfile_read_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                         const spooling_field *fields_in, int fields_out[], bool parse_values,
                         const spool_flatfile_instr *instr, const spool_flatfile_format format, FILE *file,
                         const char *filepath, const char *content) {
   DENTER(FLATFILE_LAYER);

   const ocs::tom::UniqueCheckSuspension suspension;
   bool file_opened = false;
   int token = 0;
   ocs::tom::RawListPtr list;
   const spooling_field *fields = fields_in;
   spooling_field *my_fields = nullptr;
   const char *end_token = nullptr;
   // declared before the FCLOSE() calls: their jump to FCLOSE_ERROR must not cross an initialization
   std::string new_end_token;

   SGE_CHECK_POINTER_NULL(descr, answer_list);
   SGE_CHECK_POINTER_NULL(instr, answer_list);

   /* if no file handle and no text is passed, try to open file for reading.
    * A text is what the write procedure has - the list arrives as the string an
    * editor or a file gave the client, and is parsed where the objects are
    * written (CS-2823), exactly as spool_flatfile_read_object() takes one. */
   if (file == nullptr && content == nullptr) {
      SGE_CHECK_POINTER_NULL(filepath, answer_list);

      if (sge_is_file(filepath) == 0) {
         answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_ERROROPENINGFILEFORREADING_SS,
                                 filepath, ocs_strerror(errno));
         DRETURN(nullptr);
      }

      file = fopen(filepath, "r");
      if (file == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EDISK,
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_ERROROPENINGFILEFORREADING_SS,
                                 filepath, ocs_strerror(errno));
         DRETURN(nullptr);
      }

      file_opened = true;
   }

   /* CS-2313a: JSON input is parsed by libspooljson, not the flatfile scanner. */
   if (format == SP_FORM_JSON) {
      if (fields == nullptr) {
         my_fields = spool_get_fields_to_spool(answer_list, descr, instr->spool_instr);
         if (my_fields == nullptr) {
            if (file_opened) {
               fclose(file);
            }
            DRETURN(nullptr);
         }
         fields = my_fields;
      }

      if (content != nullptr) {
         list = spool_json_read_list(answer_list, descr, fields, fields_out, content);
      } else {
         std::string json;
         bool json_read = false;
         char chunk[4097];
         size_t n;
         while ((n = fread(chunk, 1, sizeof(chunk) - 1, file)) > 0) {
            chunk[n] = '\0';
            json += chunk;   // up to a NUL in the data, as sge_dstring_append() did
            json_read = true;
         }
         // CS-3483: an empty file was passed on as nullptr, which the JSON parser dereferenced -> an empty file, or
         // one of white space only, is an error that names the file
         if (json_read && json.find_first_not_of(" \t\r\n") != std::string::npos) {
            list = spool_json_read_list(answer_list, descr, fields, fields_out, json.c_str());
         } else {
            ocs_spool_json_empty_input(answer_list, filepath);
         }
      }
      if (my_fields != nullptr) {
         spool_free_spooling_fields(my_fields);
      }
      if (file_opened) {
         fclose(file);
      }
      DRETURN(list.release());
   }

   /* initialize scanner, from the text when there is one */
   token = (content != nullptr) ? scanner_initialize_string(content)
                                : spool_scanner_initialize(file);

   if (token == SPFT_ERROR_NO_MEMORY) {
      /* messages generated in spool_get_fields_to_spool */
      spool_scanner_shutdown();

      answer_list_add_sprintf(answer_list, STATUS_EDISK,
                              ANSWER_QUALITY_ERROR, 
                              MSG_GDI_OUTOFMEMORY);

      if (file_opened) {
         FCLOSE(file);
      }
      DRETURN(nullptr);
   }

   /* if no fields are passed, retrieve them from instructions */
   if (fields == nullptr) {
      my_fields = spool_get_fields_to_spool(answer_list, descr, 
                                            instr->spool_instr);
      if (my_fields == nullptr) {
         /* messages generated in spool_get_fields_to_spool */
         spool_scanner_shutdown();
         if (file_opened) {
            FCLOSE(file);
         }
         DRETURN(nullptr);
      }

      fields = my_fields;
   }

   new_end_token = get_end_token(end_token, instr->record_end);

   list = _spool_flatfile_read_list(answer_list, descr, instr, 
                                    fields, fields_out, &token, new_end_token.c_str(),
                                    parse_values, nullptr);
   spool_scanner_shutdown();

   /* if we opened the file, we also have to close it */
   if (file_opened) {
      FCLOSE(file);
   }

   /* if we created our own fields */
   if (my_fields != nullptr) {
      my_fields = spool_free_spooling_fields(my_fields);
   }

   DRETURN(list.release());
FCLOSE_ERROR:
   DRETURN(nullptr);   // list frees the list
}

/**
 * @brief Read a list from the current scanner input
 *
 * Reads objects of @p descr until the end token, each with
 * _spool_flatfile_read_object(); the first object that cannot be read ends the
 * list.
 *
 * @param answer_list receives the messages
 * @param descr the descriptor of the elements
 * @param instr the layout of the list
 * @param fields the rows of the elements, terminated by a `NoName` row
 * @param fields_out receives the fields read, nullptr if not needed
 * @param token the current scanner token, advanced while reading
 * @param end_token characters ending the list, nullptr for none
 * @param parse_values whether to parse the attribute values
 * @param list_name the list name to skip before a record if #spool_flatfile_instr::ignore_list_name is set, or
 *                  nullptr
 * @return the owner of the list, empty if no object could be read or the list could not be created
 */
static ocs::tom::RawListPtr
_spool_flatfile_read_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                          const spool_flatfile_instr *instr, const spooling_field *fields, int fields_out[], int *token,
                          const char *end_token, bool parse_values, const char *list_name) {
   DENTER(FLATFILE_LAYER);

   bool stop = false;
   bool first_record = true;
   bool end_token_detected = false;
   std::string new_end_token;
   ocs::tom::RawListPtr list;

   try {
      list = ocs::tom::create_raw_list(descr, ocs::tom::Hashing::On, "list");
   } catch (const ocs::tom::ListCoreError &) {
      // no memory: reported as lCreateList() reported it, by an empty result
   }
   if (!list) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                              ANSWER_QUALITY_ERROR,
                              MSG_ERRORCREATINGLIST);
      DRETURN(ocs::tom::RawListPtr());
   }

   if (instr->record_end == '\0') {
      new_end_token = get_end_token(end_token, instr->record_delimiter);
   } else {
      /* we need no end token, as record_end character is 
       * an explicit end criterium 
       */
      new_end_token = instr->record_end;
   }

FF_DEBUG("read list");
   /* parse all objects in list */
   while (*token != 0 && !stop) {

      if (instr->ignore_list_name && list_name != nullptr) {
         if (strcmp(list_name, spool_text) == 0) {
FF_DEBUG("ignored token");
               *token = spool_lex();
         }
      }
  
      /* check for list end condition */
      if (is_delimiter(*token) && check_end_token(end_token, *spool_text)) {
FF_DEBUG("detected end_token");
         stop = true;
         end_token_detected = true;
         continue;
      }

      /* for subsequent records check record_delimiter */
      if (!first_record) {
         if (instr->record_delimiter != '\0') {
            if (!is_delimiter(*token) || 
                *spool_text != instr->record_delimiter) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_PARSINGLISTBADRECORDSEP_DS,
                                       spool_line,
                                       output_delimiter(instr->record_delimiter).c_str());
               stop = true;
               continue;
            }
FF_DEBUG("detected record_delimiter");
            *token = spool_lex();
         }
      }

      /* check for record_start */
      if (instr->record_start != '\0') {
         if (!is_delimiter(*token) ||
            *spool_text != instr->record_start) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_PARSINGLISTBADRECORDSTART_DS,
                                    spool_line,
                                    output_delimiter(instr->record_start).c_str());
            stop = true;
            continue;
         }
FF_DEBUG("detected record_start");
         if (instr->record_start_end_newline) {
            *token = spool_lex();
         }
         *token = spool_lex();
      }

      /* read an object */
      ocs::tom::RawElementPtr object = _spool_flatfile_read_object(answer_list, descr, nullptr, instr,
                                                                   fields, fields_out, token,
                                                                   new_end_token.c_str(), parse_values);

      /* store object */
      if (object) {
         list->push_back(std::move(object));
      } else {
         /* if no object was read due to an error, a message has been
          * created in _spool_flatfile_read_object
          */
         stop = true;
         continue;
      }
      
      /* check for record_end */
      if (instr->record_end != '\0') {
         if (!is_delimiter(*token) ||
            *spool_text != instr->record_end) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_PARSINGLISTBADRECORDEND_DS,
                                    spool_line,
                                    output_delimiter(instr->record_end).c_str());
            stop = true;
            continue;
         }
FF_DEBUG("detected record_end");
         if (instr->record_start_end_newline) {
            *token = spool_lex();
         }
         *token = spool_lex();
      }

      first_record = false;
   } /* while */

   if (!end_token_detected) {
      *token = spool_lex();
   }

FF_DEBUG("after parsing list");

   /* if no objects could be read, we need no list */
   if (list.get().empty()) {
      list.reset();
   }

   DRETURN(list);
}

/**
 * @brief The rows a recursive list is written with: the id field of each element only
 *
 * The id field is known only at run time, from the layout; its row takes the
 * spooling record of the field from ocs_spool_field_ops_of(), as every row has it.
 *
 * @param instr the layout, whose #recursion_info_t::id_field names the id field, a field of the object model
 * @return the id row and the terminating row, all other members zero
 */
static std::vector<spooling_field> get_recursion_field_list(const spool_flatfile_instr *instr) {
   DENTER(FLATFILE_LAYER);

   /* Only 2 entries in a recursion field list, value initialised, i.e. zeroed */
   std::vector<spooling_field> fields(2);
   fields[0].nm = instr->recursion_info.id_field;
   fields[0].ops = ocs_spool_field_ops_of(instr->recursion_info.id_field);
   fields[1].nm = NoName;

   DRETURN(fields);
}

/**
 * @brief Find the first expected field that the input did not contain
 *
 * Used after a read to tell the user which attribute is missing from the file
 * they just edited, rather than failing with a generic parse error.
 *
 * @param in   the fields that were expected, terminated by `NoName`
 * @param out  the fields actually read, terminated by `NoName`
 * @param alpp receives a message naming the first missing attribute
 *
 * @return the field number of the first field of `in` that is not in
 *         `out`, or `NoName` if the input was complete
 */
int spool_get_unprocessed_field(spooling_field in[], int out[], ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   int count = 0;
   
   while (in[count].nm != NoName) {
      int counter = 0;
      
      while (out[counter] != NoName) {
         if (out[counter] == in[count].nm) {
            break;
         }
         
         counter++;
      }
      
      if (out[counter] == NoName) {
         answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_FLATFILE_ATTRIBISMISSING_S,
                                 (in[count].name == nullptr) ? ocs::tom::field_name(in[count].nm) : in[count].name);
         return in[count].nm;
      }
      
      count++;
   }   
   
   return NoName;
}

/**
 * @brief Count the entries of a field array
 *
 * @param fields the array, terminated by a `NoName` entry
 *
 * @return the number of entries **including** the terminator, so one more
 *         than the number of real fields
 *
 * @note The single caller sizes its array with `spool_get_number_of_fields(fields) + 1`
 *       integers, which is therefore two more than it needs. Harmless, but it
 *       reads as though the terminator were not counted.
 */
int spool_get_number_of_fields(const spooling_field fields[]) {
   int count = 0;
   
   while (fields[count++].nm != NoName);
   
   return count;
}

/**
 * @brief Breaks up long lines by splitting on
 *
 * Splits lines greater than MAX_LINE_LENGTH on commas and whitespace.  It
 * tries to choose the most convenient place to insert the break.  The break
 * consists of a space followed by a backslash followed by a new line
 * followed by enough spaces to indent the next line to the beginning of the
 * second word in the first line.  Lines are considered to be demarkated by
 * newlines.
 *
 * A piece of the input is copied to the output at most `MAX_STRING_SIZE - 1` characters at a time, as through the
 * fixed buffer this used before; the output is not shortened by that.
 *
 * @param buffer The output to be split. It is replaced by the split output.
 */
static void spool_flatfile_add_line_breaks(std::string &buffer) {
   size_t index = 0;
   size_t word = 0;
   // the continuation and the indentation of the following lines, none while no line is split
   std::optional<std::string> indent_str;
   bool first_line = true;

   /* This happens when qconf -aconf is used. */
   if (buffer.empty()) {
      return;
   }

   // a copy, the buffer is cleared and refilled from it
   const std::string orig{buffer};
   const char *strp = orig.c_str();

   buffer.clear();

   /* Loop as long as the string is longer than the max length. */
   while (strlen(strp) > MAX_LINE_LENGTH - word) {
      /* Account for newlines */
      const char *newlp = strchr(strp, '\n');
      index = (newlp != nullptr) ? static_cast<size_t>(newlp - strp) : 0;
      
      if ((newlp != nullptr) && (index <= MAX_LINE_LENGTH - word)) {
         buffer.append(strp, index + 1);

         strp = newlp + 1;

         /* Reset to the first line */
         first_line = true;
         
         if (indent_str) {
            indent_str.reset();
            word = 0;
         }
         
         continue;
      }
      
      /* Build the indent string by finding the beginning of the second word in
       * the line. */
      if (!indent_str) {
         /* Word should always be 0 when we enter this function, but I'll set
          * it again, just to be sure. */
         word = 0;
         
         /* Find the first whitespace or equals; a line without one ends the word at its end (the search ran past
          * the end of the text before) */
         while (strp[word] != '\0' && !isspace(strp[word]) && (strp[word] != '=')) {
            word++;
         }
         
         /* Now find the next non-whitespace, non-equals to mark the beginning
          * of the second word.  I am assuming this will always work because
          * with the current file formats it does always work. */
         while (isspace(strp[word]) || (strp[word] == '=')) {
            word++;
         }
         
         indent_str = std::string{" \\\n"} + std::string(word, ' ');
      }
      
      /* Remove any leading spaces */
      if (!first_line) {
         while (isspace(*strp)) {
            strp++;
         }
      }

      // The searches below start at a fixed column. Where the rest of the text is shorter than that - after the
      // leading spaces were removed, after a cut of MAX_STRING_SIZE - 1 characters, or for a first word of 79 or 80
      // characters, where the column wraps around - they read past its end before; they start at its last
      // character now, which changes nothing where the text is long enough.
      const size_t len = strlen(strp);
      const size_t last = (len > 0) ? len - 1 : 0;
      
      /* Break on the last available whitespace or comma */
      /* We have to account for the fact that on all lines after the first, the
       * line length is decreased by the indentation. */
      /* On the first line, we have to start looking at the end of the line and
       * stop looking before we reach the delimiter before the second word.  In
       * both cases, we start two charcters from the "end" so that there's
       * room for a space and a backslash. */
      if (first_line) {
         for (index = std::min<size_t>(MAX_LINE_LENGTH - 2, last); index > word; index--) {
            if (isspace(strp[index]) || 
                ((index < MAX_LINE_LENGTH - 2) && (strp[index] == ','))) {
               break;
            }
         }
      }
      /* On later lines, we start looking at the end of the line, adjusted for
       * the amount of space we will indent it, and we stop looking at the
       * second character on the line, since having the first character as a
       * break point is useless. */
      else {
         for (index = std::min<size_t>(MAX_LINE_LENGTH - word - 2, last); index >= 1; index--) {
            if (isspace(strp[index]) ||
                ((index < MAX_LINE_LENGTH - word - 2) &&
                 (strp[index] == ','))) {
               break;
            }
         }
      }
      
      if (isspace(strp[index])) {
         buffer.append(strp, index);
         buffer.append(*indent_str);

         strp += index + 1;
         
         first_line = false;
         continue;
      } else if (strp[index] == ',') {
         buffer.append(strp, index + 1);
         buffer.append(*indent_str);

         strp += index + 1;
         
         first_line = false;
         continue;
      } else {
         /* Break on the first whitespace past the end of the line */
         /* Break on the last available whitespace or comma */
         /* We have to account for the fact that on all lines after the first, the
          * line length is decreased by the indentation. */
         /* On the first line, we start looking at the end of the line. */
         if (first_line) {
            index = std::min<size_t>(MAX_LINE_LENGTH - 2, len);

            while ((index < MAX_STRING_SIZE - 1) && (strp[index] != '\0')) {
               if (isspace(strp[index]) || (strp[index] == ',') ||
                   (strp[index] == '\n')) {
                  break;
               }

               index++;
            }
         } else {
         /* On later lines, we start looking at the end of the line, adjusted for
          * the amount of space we will indent it. */
            index = std::min<size_t>(MAX_LINE_LENGTH - word - 2, len);

            while ((index < MAX_STRING_SIZE - 1) && (strp[index] != '\0')) {
               if (isspace(strp[index]) || (strp[index] == ',') ||
                   (strp[index] == '\n')) {
                  break;
               }

               index++;
            }
         }

         if (strp[index] == '\n') {
            buffer.append(strp, index + 1);

            strp += index + 1;
            
            /* Reset to first line */
            first_line = true;
            word = 0;

            /* Release the indent string because each line may have different
             * indentation */
            indent_str.reset();
            continue;
         } else if (isspace (strp[index])) {
            buffer.append(strp, index);
            buffer.append(*indent_str);

            strp += index + 1;
            
            first_line = false;
            continue;
         } else if (strp[index] == ',') {
            buffer.append(strp, index + 1);
            buffer.append(*indent_str);

            strp += index + 1;

            first_line = false;
            continue;
         } else if (index == MAX_STRING_SIZE - 1) {
            buffer.append(strp, MAX_STRING_SIZE - 1);
            
            strp += MAX_STRING_SIZE - 1;
            
            continue;
         } else {
            /* There's no spaces or commas, and hence nothing we can do. */
            break; /* while */
         }
      } /* else */
   } /* while */

   buffer.append(strp);
}
