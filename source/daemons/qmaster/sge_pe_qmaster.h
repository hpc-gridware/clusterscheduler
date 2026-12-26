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
 * @brief Parallel environments, and the slots booked against them
 */

#include "sge_c_gdi.h"
#include "uti/sge_monitor.h"
#include "sgeobj/sge_daemonize.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/sge_answer.h"

/** @brief Check the references of a parallel environment to other objects
 *
 * The access lists named in `user_lists` and `xuser_lists` must exist (CS-2916).
 *
 * @param pe the parallel environment or the request, PE
 * @param alpp receives the reason of a failure
 * @param master_userset_list the access lists, US
 * @return true when every access list named exists
 */
bool
pe_verify_references(ocs::tom::ConstElement<ocs::tom::PE> pe, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                     ocs::tom::ConstList<ocs::tom::US> master_userset_list);

/* funtions called from within gdi framework in qmaster */
int
pe_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
       ocs::tom::Element<ocs::tom::PE> new_pe, ocs::tom::Element<ocs::tom::PE> pe, int add, const char *ruser,
       const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd, ocs::gdi::SubCommand sub_command,
       monitoring_t *monitor);

int
pe_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         ocs::tom::ConstElement<ocs::tom::PE> pep, gdi_object_t *object);

int
pe_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::Element<ocs::tom::PE> ep,
           ocs::tom::ConstElement<ocs::tom::PE> old_ep, gdi_object_t *object, ocs_gdi_post_processing *post,
           monitoring_t *monitor);

/* funtions called via gdi and inside the qmaster */
int
sge_del_pe(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::PE> pep,
           ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost);

/* to do at qmasters startup */
void
debit_all_jobs_from_pes(ocs::tom::List<ocs::tom::PE> pe_list);

/** @brief Book a job's slots against a parallel environment
 *
 * @param pep see the brief above
 * @param slots see the brief above
 * @param job_id see the brief above
 *
 * @warning Declared here but defined nowhere in the tree, and called from
 *          nowhere either. Kept because removing a declaration is a code
 *          change; see the dead-declaration list.
 */
void
debit_job_from_pe(ocs::tom::ElementData *pep, int slots, uint32_t job_id);

/** @brief Give a job's slots back to a parallel environment
 *
 * @param pep see the brief above
 * @param slots see the brief above
 * @param job_id see the brief above
 *
 * @warning Declared here but defined nowhere in the tree, and called from
 *          nowhere either. Kept because removing a declaration is a code
 *          change; see the dead-declaration list.
 */
void
reverse_job_from_pe(ocs::tom::ElementData *pep, int slots, uint32_t job_id);

void
pe_diff_usersets(ocs::tom::ConstElement<ocs::tom::PE> new_pe, ocs::tom::ConstElement<ocs::tom::PE> old_pe,
                 ocs::tom::ListPtr<ocs::tom::US> *new_acl, ocs::tom::ListPtr<ocs::tom::US> *old_acl);
