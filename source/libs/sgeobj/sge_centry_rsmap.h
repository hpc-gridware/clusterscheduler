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

#include <string>

#include "basis_types.h"
#include "cull/cull_list.h"
#include "uti/sge_dstring.h"

bool centry_check_rsmap(lList **answer_list, u_long32 status, const char* attrname);

bool centry_check_rsmap_characteristics(lList **answer_list, lListElem *centry,
                                        const lList *master_centry_list);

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

bool centry_rsmap_request_is_job_scope(const lListElem *centry);

bool centry_rsmap_check_request_params(lList **answer_list, const lListElem *centry,
                                       const lList *master_centry_list);

bool centry_rsmap_get_request_param(const lListElem *centry, const char *param, std::string &value);


bool centry_rsmap_resolve_request_properties(const lListElem *centry,
                                            const lList *master_centry_list, lList **required);

lList *centry_rsmap_group_keys(const lListElem *resource_definition, const char *key_name);

u_long32 centry_rsmap_free(const lListElem *resource_definition, const lList *taken,
                           const char *id_expr, const lList *required_props = nullptr);

u_long32 centry_rsmap_group_free(const lListElem *resource_definition, const lList *taken,
                                 const char *key_name, const char *key,
                                 const char *id_expr = nullptr,
                                 const lList *required_props = nullptr);

const char *centry_rsmap_best_free_group(const lListElem *resource_definition,
                                         const lList *taken,
                                         const char *key_name, u_long32 *free_amount,
                                         const char *id_expr = nullptr,
                                         const lList *required_props = nullptr);

bool centry_rsmap_select_instances(const lListElem *resource_definition,
                                   const lList *taken, const lList *already,
                                   u_long32 amount, lList **selected,
                                   const char *id_expr = nullptr,
                                   const lList *required_props = nullptr);

bool centry_rsmap_select_group_instances(const lListElem *resource_definition,
                                         const lList *taken,
                                         const lList *already, const char *key_name,
                                         u_long32 amount, lList **selected,
                                         const char *id_expr = nullptr,
                                         const lList *required_props = nullptr,
                                         const char *required_key = nullptr);

const char *centry_rsmap_best_free_id(const lListElem *resource_definition,
                                      const lList *taken,
                                      u_long32 *free_amount, const char *id_expr = nullptr,
                                      const lList *required_props = nullptr);


bool centry_rsmap_expand_implicit_ids(lList **answer_list, lListElem *centry, u_long32 max_ids);

bool centry_list_rsmap_expand_implicit_ids(lList **answer_list, lList *centry_list);

