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
 *  Portions of this software are Copyright (c) 2024-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Host groups, and the queue instances that follow their membership
 */

#include <functional>

#include "sge_c_gdi.h"
#include "uti/sge_monitor.h"
#include "sgeobj/sge_daemonize.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/sge_answer.h"

/** @brief Check the references of a host group read as a whole
 *
 * A matcher is well formed, no queue host group is a member, every host group named as a member exists and a host
 * that becomes a direct member resolves; a cycle is not checked here (CS-2916).
 *
 * @param hgroup the host group read, HGRP
 * @param stored the stored host group of that name, an empty handle when it is new
 * @param answer_list receives the reason of a failure
 * @param group_exists tells whether a host group of a name exists
 * @return true when every member is acceptable
 */
bool
hgroup_verify_references(ocs::tom::ConstElement<ocs::tom::HGRP> hgroup, ocs::tom::ConstElement<ocs::tom::HGRP> stored,
                         ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                         const std::function<bool(const char *)> &group_exists);

int
hgroup_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::Element<ocs::tom::HGRP> hgroup,
               ocs::tom::ConstElement<ocs::tom::HGRP> old_hgroup, gdi_object_t *object, ocs_gdi_post_processing *post,
               monitoring_t *monitor);

/* CS-2451: refresh the resolved-host cache of a group and of every group that
 * references it, then let the caller send one HGROUP_MOD per referencee. Used by
 * hgroup_success() and by the @exec_hosts sync in sge_host_qmaster.cc (CS-2438
 * chunk 7), which changes a host group without going through the GDI path. */
void
hgroup_refresh_caches(ocs::tom::Element<ocs::tom::HGRP> hgroup, ocs::tom::List<ocs::tom::HGRP> master_hgroup_list,
                      ocs::tom::ListPtr<ocs::tom::HR> &referencees);

void
hgroup_send_referencee_events(ocs::tom::ConstList<ocs::tom::HR> referencees,
                              ocs::tom::List<ocs::tom::HGRP> master_hgroup_list, uint64_t gdi_session);

void
hgroup_refresh_matcher_caches(ocs::tom::List<ocs::tom::HGRP> master_hgroup_list,
                              ocs::tom::ListPtr<ocs::tom::HR> &refreshed);

/* CS-2438 chunk 7: install the queue copies a membership change produced, and
 * discard them if the change is abandoned. Shared with the @exec_hosts sync. */
void
hgroup_commit(ocs::tom::Element<ocs::tom::HGRP> hgroup, uint64_t gdi_session, monitoring_t *monitor);

void
hgroup_rollback_cqueues(ocs::tom::Element<ocs::tom::HGRP> hgroup);

int
hgroup_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
           ocs::tom::Element<ocs::tom::HGRP> hgroup, ocs::tom::Element<ocs::tom::HGRP> reduced_elem, int add,
           const char *ruser, const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd,
           ocs::gdi::SubCommand sub_command, monitoring_t *monitor);

int
hgroup_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
             ocs::tom::Element<ocs::tom::HGRP> this_elem, gdi_object_t *object);

int
hgroup_del(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::HGRP> cep,
           ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost);
