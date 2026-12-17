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
 *  Copyright: 2007 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Batching the scheduler's orders and sending them to qmaster
 */

#include <deque>
#include <memory>

#include "gdi/ocs_gdi_Request.h"
#include "sched/sge_orders.h"
#include "sgeobj/sge_answer.h"

/** @brief The orders the scheduler has assembled but not yet sent
 *
 * A scheduling run produces thousands of orders; they are collected here and
 * shipped as one multi-request, because a round trip per order would cost more
 * than the run itself.
 */
struct gdi_request_queue_t {
   ocs::tom::ListData *order_list = nullptr;   ///< The orders collected so far
   /// The GDI requests sent but not yet acknowledged, oldest first
   std::deque<std::unique_ptr<ocs::gdi::Request>> request_list;
};

extern gdi_request_queue_t Master_Request_Queue;   ///< @copybrief gdi_request_queue_t

bool
schedd_order_initialize();

bool
schedd_order_destroy();

bool
sge_schedd_add_gdi_order_request(order_t *orders, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                 ocs::tom::ListData **order_list);

bool
sge_schedd_send_orders(order_t *orders, ocs::tom::ListPtr<ocs::tom::OR> &order_list,
                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name);

bool
sge_schedd_block_until_orders_processed(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
