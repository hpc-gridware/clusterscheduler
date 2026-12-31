#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024,2026 HPC-Gridware GmbH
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
 * @brief Declarations for checks specific to RSMAP resources
 *
 * @see sge_centry_rsmap.cc
 */

#include <cinttypes>
#include <string>
#include "tom/ocs_Types.h"

#include <vector>

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/sge_answer.h"

bool centry_check_rsmap(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint32_t status, const char* attrname);

bool centry_check_rsmap_characteristics(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                        ocs::tom::Element<ocs::tom::CE> centry,
                                        ocs::tom::ConstList<ocs::tom::CE> master_centry_list);

bool centry_rsmap_expand_implicit_ids(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                      ocs::tom::Element<ocs::tom::CE> centry, uint32_t max_ids);

/**
 * The parameters a resource map request may carry in brackets after its amount. The names are
 * keywords inside the brackets of a resource map: they cannot be used as the name of a
 * characteristic. Outside the brackets a complex of such a name is an ordinary resource.
 */
extern const char *const RSMAP_REQUEST_PARAM_ID;
extern const char *const RSMAP_REQUEST_PARAM_SAME;
extern const char *const RSMAP_REQUEST_PARAM_SCOPE;
extern const char *const RSMAP_REQUEST_PARAM_DISTINCT;
extern const char *const RSMAP_REQUEST_PARAM_BIND;

/**
 * The keyword of a resource map definition saying how many jobs or tasks can share an id, e.g.
 * gpu=8(0[shared=4] 1[shared=4]). It is not a characteristic: the reader stores it as the count
 * of the id. It is a keyword inside the brackets like the request parameters, and it is refused
 * in a request.
 */
extern const char *const RSMAP_PARAM_SHARED;

/**
 * The values scope= takes: how far a same= constraint reaches. "host" is the default and what
 * same= has always meant.
 */
extern const char *const RSMAP_REQUEST_PARAM_SCOPE_HOST;
extern const char *const RSMAP_REQUEST_PARAM_SCOPE_JOB;

bool centry_rsmap_is_reserved_param(const char *name);

bool centry_rsmap_request_is_job_scope(ocs::tom::ConstElement<ocs::tom::CE> centry);

bool centry_rsmap_check_request_params(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                       ocs::tom::ConstElement<ocs::tom::CE> centry,
                                       ocs::tom::ConstList<ocs::tom::CE> master_centry_list);

[[nodiscard]] std::vector<std::string>
ocs_centry_rsmap_request_complexes(ocs::tom::ConstElement<ocs::tom::CE> request);

bool centry_rsmap_get_request_param(ocs::tom::ConstElement<ocs::tom::CE> centry, const char *param, std::string &value);

[[nodiscard]] ocs::tom::ListPtr<ocs::tom::CE>
centry_rsmap_resolve_request_properties(ocs::tom::ConstElement<ocs::tom::CE> centry,
                                        ocs::tom::ConstList<ocs::tom::CE> master_centry_list);

[[nodiscard]] ocs::tom::ListPtr<ocs::tom::ST>
centry_rsmap_group_keys(ocs::tom::ConstElement<ocs::tom::CE> resource_definition, const char *key_name);

uint32_t centry_rsmap_free(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                           ocs::tom::ConstList<ocs::tom::RESL> taken, const char *id_expr,
                           ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr);

uint32_t centry_rsmap_group_free(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                                 ocs::tom::ConstList<ocs::tom::RESL> taken, const char *key_name, const char *key,
                                 const char *id_expr = nullptr,
                                 ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr);

const char *centry_rsmap_best_free_group(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                                         ocs::tom::ConstList<ocs::tom::RESL> taken, const char *key_name,
                                         uint32_t *free_amount, const char *id_expr = nullptr,
                                         ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr);

[[nodiscard]] ocs::tom::ListPtr<ocs::tom::RESL>
centry_rsmap_select_instances(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                              ocs::tom::ConstList<ocs::tom::RESL> taken, ocs::tom::ConstList<ocs::tom::RESL> already,
                              uint32_t amount, const char *id_expr = nullptr,
                              ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr);

[[nodiscard]] ocs::tom::ListPtr<ocs::tom::RESL>
centry_rsmap_select_group_instances(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                                    ocs::tom::ConstList<ocs::tom::RESL> taken,
                                    ocs::tom::ConstList<ocs::tom::RESL> already, const char *key_name,
                                    uint32_t amount, const char *id_expr = nullptr,
                                    ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr,
                                    const char *required_key = nullptr);

const char *centry_rsmap_best_free_id(ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                                      ocs::tom::ConstList<ocs::tom::RESL> taken, uint32_t *free_amount,
                                      const char *id_expr = nullptr,
                                      ocs::tom::ConstList<ocs::tom::CE> required_props = nullptr);

bool centry_list_rsmap_expand_implicit_ids(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                           ocs::tom::List<ocs::tom::CE> centry_list);
