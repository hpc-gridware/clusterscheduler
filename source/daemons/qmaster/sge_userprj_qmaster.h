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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Users and projects
 */

#include "sge_c_gdi.h"
#include "sge_qmaster_timed_event.h"
#include "uti/sge_monitor.h"
#include "sgeobj/sge_daemonize.h"

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_US.h"

/** @brief Check the references of a user to other objects
 *
 * The default project, when one is named, must exist (CS-2916).
 *
 * @param user the user or the request, UU
 * @param alpp receives the reason of a failure
 * @param master_project_list the projects, PR
 * @return true when the default project exists or none is named
 */
bool
user_verify_references(ocs::tom::ConstElement<ocs::tom::UU> user, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                       ocs::tom::ConstList<ocs::tom::PR> master_project_list);

/** @brief Check the references of a project to other objects
 *
 * The access lists named in `acl` and `xacl` must exist (CS-2916).
 *
 * @param project the project or the request, PR
 * @param alpp receives the reason of a failure
 * @param master_userset_list the access lists, US
 * @return true when every access list named exists
 */
bool
project_verify_references(ocs::tom::ConstElement<ocs::tom::PR> project, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                          ocs::tom::ConstList<ocs::tom::US> master_userset_list);

// the gdi_object_t table functions of users and projects, instantiated for ocs::tom::UU and ocs::tom::PR
template <ocs::tom::ObjectType T>
int
userprj_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::Element<T> ep,
                ocs::tom::ConstElement<T> old_ep, gdi_object_t *object, ocs_gdi_post_processing *post,
                monitoring_t *monitor);

template <ocs::tom::ObjectType T>
int
userprj_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
            ocs::tom::Element<T> modp, ocs::tom::Element<T> ep, int add, const char *ruser, const char *rhost,
            gdi_object_t *object, ocs::gdi::Command cmd, ocs::gdi::SubCommand sub_command, monitoring_t *monitor);

template <ocs::tom::ObjectType T>
int
userprj_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
              ocs::tom::ConstElement<T> upe, gdi_object_t *object);

int
sge_del_userprj(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::UU> up_ep,
                ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::List<ocs::tom::UU> upl, const char *ruser,
                const char *rhost);
int
sge_del_userprj(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::PR> up_ep,
                ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::List<ocs::tom::PR> upl, const char *ruser,
                const char *rhost);

int
verify_project_list(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ConstList<ocs::tom::PR> name_list,
                    ocs::tom::ConstList<ocs::tom::PR> userprj_list, const char *attr_name, const char *obj_descr,
                    const char *obj_name);

void
sge_automatic_user_cleanup_handler(te_event_t anEvent, monitoring_t *monitor);

int
sge_add_auto_user(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *user,
                  ocs::tom::ListPtr<ocs::tom::AN> *alpp, monitoring_t *monitor);

void
project_update_categories(ocs::tom::ConstList<ocs::tom::PR> added, ocs::tom::ConstList<ocs::tom::PR> removed,
                          uint64_t gdi_session);
