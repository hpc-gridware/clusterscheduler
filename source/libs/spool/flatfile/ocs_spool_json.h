#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Rendering objects as JSON, for `qconf -fmt json`
 */

#include <cstdint>
#include <string>

#include "tom/ocs_Types.h"
#include "tom/ocs_Raw.h"
#include "spool/sge_spooling_utilities.h"
#include "sgeobj/sge_answer.h"

/** @brief How numeric TIME and MEM values are rendered in JSON (CS-2313a)
 *
 * `INT` and `DOUBLE` are always numbers and unlimited is always `"INFINITY"`,
 * in either mode - only TIME and MEM are affected.
 *
 * `qconf` sets this from `-fmtval`. Programmatic callers that need machine
 * values - the event interface feeding the python API - pin
 * #OCS_JSON_VALUES_NUMERIC so that a user preference cannot change what they
 * receive.
 */
enum ocs_json_value_format {
   OCS_JSON_VALUES_COMPACT,   ///< The human readable unit and colon strings, `"2.000G"`, `"0:5:0"` - the default
   OCS_JSON_VALUES_NUMERIC    ///< Native numbers: bytes for MEM, seconds for TIME
};

/** @brief The value format in effect, see #ocs_json_value_format */
extern ocs_json_value_format ocs_json_value_format_opt;

/*
 * CS-2313a: generic JSON serialization (qconf -fmt json), driven by the same
 * spooling_field descriptors the flatfile (plain) writer uses. The format
 * dispatch in libs/spool/flatfile delegates the SP_FORM_JSON case here.
 *
 * Both functions append a pretty-printed JSON document (with a $schema/$id
 * envelope) to @p out and return true on success.
 */
/**
 * @brief One derived key of a JSON document
 *
 * A key that has no attribute of its own behind it, carrying a projection of one
 * that has. The matching case, and the reason this exists, is the member list of
 * a host group (CS-2680, N-I-14): it holds three classes of entry as alike
 * strings, and a program reading along should not have to guess which is which
 * from the text.
 *
 * Derived keys are written **in addition** to the fields, never instead of them,
 * so the document a reader already knows stays whole.
 */
struct ocs_json_derived_list {
   const char *key;      ///< the JSON key; a nullptr key terminates the array
   const ocs::tom::ListData *names;   ///< the values, as a list of name elements
   int keynm;            ///< the attribute of an element holding the name
};

bool
spool_json_write_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawElement object,
                        const spooling_field *fields, std::string &out);

bool
spool_json_write_object_ex(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawElement object,
                           const spooling_field *fields,
                           const ocs_json_derived_list *derived, std::string &out);

bool
spool_json_write_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list,
                      const spooling_field *fields, std::string &out);

/* Write a bare name list (e.g. managers, admin hosts) as a JSON array of the @p keynm
 * field of each element, wrapped in the same $schema/$id envelope as the object lists. */
bool
spool_json_write_name_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list, int keynm,
                           std::string &out);

/* Like spool_json_write_name_list but with an explicit @p type_name for the envelope, for
 * lists whose element type is not a registered object and would otherwise be reported as
 * "unknown" (CS-2431: -sm/-so now read UE entries of the reserved access lists). */
bool
spool_json_write_name_list_ex(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list, int keynm,
                              const char *type_name, std::string &out);

/* Like spool_json_write_list but with an explicit @p type_name for the envelope $id and
 * the array key (for lists whose element type is not a registered object, e.g. -stl). */
bool
spool_json_write_typed_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list,
                            const spooling_field *fields, const char *type_name, std::string &out);

/* Like spool_json_write_typed_list but with separate @p id_name (for the schema $id) and
 * @p envelope_name (the array key), for an object queried both as a list and individually
 * (e.g. the categories: array key "category" but "category-list" schema id). */
bool
spool_json_write_typed_list_ex(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawList list,
                               const spooling_field *fields, const char *id_name,
                               const char *envelope_name, std::string &out);

/* Like spool_json_write_object but with an explicit @p type_name for the envelope $id
 * (for objects whose type cannot be resolved by content, e.g. a sharetree STN node). */
bool
spool_json_write_typed_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstRawElement object,
                              const spooling_field *fields, const char *type_name, std::string &out);

/*
 * Parse a JSON document (produced by the writers above) back into an element
 * or list, returned as its owner (empty on error). @p fields_out (if non-null)
 * receives the set of field ids found, for the caller's unprocessed-field check
 * (as the ASCII reader does).
 */
ocs::tom::RawElementPtr
spool_json_read_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                       const spooling_field *fields, int fields_out[], const char *json_text);

ocs::tom::RawListPtr
spool_json_read_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::FieldDescr *descr,
                     const spooling_field *fields, int fields_out[], const char *json_text);

/**
 * @brief Parse a local ISO date-time string ("2026-06-13T14:30:13" or with a space) into a gmt64 timestamp
 *
 * @param s the string
 * @return the gmt64 timestamp, 0 for an empty or unparsable string
 */
uint64_t
ocs_spool_json_datetime_from_string(const char *s);
