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
 * @brief Execution, submit and admin hosts
 */

#include "uti/sge_monitor.h"

#include "sgeobj/sge_daemonize.h"
#include "gdi/ocs_gdi_Packet.h"

#include "sge_c_gdi.h"
#include "sge_qmaster_timed_event.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_LR.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_CE.h"

/** @brief Check the references of an execution host to other objects
 *
 * Access lists, projects and complex attributes the host or the request names must exist; the names of
 * `load_scaling` and `report_variables` only when @p sub_command does not remove (CS-2916).
 *
 * @param eh the host or the request, EH
 * @param alpp receives the reason of a failure
 * @param sub_command how the request is merged, ocs::gdi::SubCommand::NONE for a whole host
 * @param object_name the name of the object type, for the messages
 * @param master_userset_list the access lists, US
 * @param master_project_list the projects, PR
 * @param master_centry_list the complex attributes, CE
 * @return true when every name exists
 */
bool
host_verify_references(ocs::tom::ConstElement<ocs::tom::EH> eh, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                       ocs::gdi::SubCommand sub_command, const char *object_name,
                       ocs::tom::ConstList<ocs::tom::US> master_userset_list,
                       ocs::tom::ConstList<ocs::tom::PR> master_project_list,
                       ocs::tom::ConstList<ocs::tom::CE> master_centry_list);

void
sge_automatic_host_cleanup_handler(te_event_t anEvent, monitoring_t *monitor);

/* funtions called via gdi and inside the qmaster */
int
sge_del_host(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::EH> hep,
             ocs::tom::ListPtr<ocs::tom::AN> *alpp,
             char *ruser, char *rhost, ocs::gdi::Target target, ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list,
             monitoring_t *monitor);

int
host_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
           ocs::tom::ConstElement<ocs::tom::EH> ep, gdi_object_t *object);

int
host_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         ocs::tom::Element<ocs::tom::EH> new_eh, ocs::tom::Element<ocs::tom::EH> reduced, int add,
         const char *ruser, const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd,
         ocs::gdi::SubCommand sub_command, monitoring_t *monitor);

int
host_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::Element<ocs::tom::EH> ep,
             ocs::tom::ConstElement<ocs::tom::EH> old_ep, gdi_object_t *object, ocs_gdi_post_processing *post,
             monitoring_t *monitor);

/* CS-2438 chunk 7: rebuild the reserved "@exec_hosts" group from the execution
 * host list, excluding the "global"/"template" pseudo-hosts. Returns true if the
 * membership changed. Pass send_events=false during qmaster startup. */
bool
host_sync_exec_hostgroup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor,
                         bool send_events);

bool
ocs_host_sync_exec_hostgroup_of_task(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor);

void
sge_mark_unheard(ocs::tom::Element<ocs::tom::EH> hep, uint64_t gdi_session);

int
sge_add_host_of_type(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const char *hostname, ocs::gdi::Target target, monitoring_t *monitor);

void
sge_gdi_kill_exechost(ocs::gdi::Packet *packet, ocs::gdi::Task *task);

void
sge_update_load_values(const char *rhost, const char *real_host, ocs::tom::List<ocs::tom::LR> lp, uint64_t gdi_session);

void
sge_load_value_cleanup_handler(te_event_t anEvent, monitoring_t *monitor);

int
sge_execd_startedup(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::EH> hep,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost, ocs::gdi::Target target,
                    monitoring_t *monitor, bool is_restart);

uint32_t
load_report_interval(ocs::tom::Element<ocs::tom::EH> hep);

uint64_t
host_unheard_timeout(ocs::tom::Element<ocs::tom::EH> hep);

bool
host_list_add_missing_href(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstList<ocs::tom::EH> this_list,
                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ConstList<ocs::tom::HR> href_list,
                           monitoring_t *monitor);

void
host_diff_projects(ocs::tom::ConstElement<ocs::tom::EH> new_host, ocs::tom::ConstElement<ocs::tom::EH> old,
                   ocs::tom::ListPtr<ocs::tom::PR> *new_prj, ocs::tom::ListPtr<ocs::tom::PR> *old_prj);

void
host_diff_usersets(ocs::tom::ConstElement<ocs::tom::EH> new_host, ocs::tom::ConstElement<ocs::tom::EH> old,
                   ocs::tom::ListPtr<ocs::tom::US> *new_acl, ocs::tom::ListPtr<ocs::tom::US> *old_acl);


void
host_initalitze_timer();
