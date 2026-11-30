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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Batching the scheduler's orders and sending them to qmaster
 */

#include <array>
#include <cstring>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_sl.h"

#include "sgeobj/sge_answer.h"

#include "sge_sched_order.h"

#include "msg_common.h"

/** @brief @copybrief gdi_request_queue_t */
gdi_request_queue_t Master_Request_Queue;

/** @brief Prepare the buffers the scheduler's orders are collected in
 * @return true on success
 */
bool
schedd_order_initialize() {
   DENTER(TOP_LAYER);

   bool ret = true;

   Master_Request_Queue.order_list = nullptr;
   ret &= sge_sl_create(&Master_Request_Queue.request_list);
   DRETURN(ret);
}

/** @brief Release the order buffers
 * @return true on success
 */
bool
schedd_order_destroy() {
   DENTER(TOP_LAYER);

   bool ret = true;

   ret &= sge_sl_destroy(&Master_Request_Queue.request_list, nullptr);
   DRETURN(ret);
}


/** @brief Send the assembled batch of orders to qmaster
 * @param orders the order buffers being assembled
 * @param order_list the orders to send; handed over and empty afterwards
 * @param answer_list receives messages for the caller
 * @param name what the batch is, for the log
 * @return true on success
 */
bool
sge_schedd_send_orders(order_t *orders, ocs::tom::ListPtr<ocs::tom::OR> &order_list,
                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (!order_list->empty()) {
      /*
       * Add the new orders 
       */
      if (Master_Request_Queue.order_list == nullptr) {
         // the GDI request takes the batch over as a raw list
         Master_Request_Queue.order_list = order_list.release();
      } else {
         ocs::tom::List<ocs::tom::OR>::from_typed(Master_Request_Queue.order_list).splice(std::move(order_list));
      }

      ret = sge_schedd_add_gdi_order_request(orders, answer_list, &Master_Request_Queue.order_list);
   }
   order_list.reset();

   DRETURN(ret);
}

/** @brief Add one batch of orders to the multi-request being assembled
 *
 * Orders are batched rather than sent one at a time: a scheduling run produces
 * thousands of them, and each would otherwise be a separate GDI round trip.
 *
 * @param orders the order buffers being assembled
 * @param answer_list receives messages for the caller
 * @param order_list the orders to add
 * @return true on success
 */
bool
sge_schedd_add_gdi_order_request(order_t *orders, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                 ocs::tom::ListData **order_list) {
   DENTER(TOP_LAYER);
   bool ret = true;
   auto *gdi_multi = new ocs::gdi::Request();

   if (gdi_multi != nullptr) {
      int order_id;

      // the batch is the order list of Master_Request_Queue, OR by construction
      auto batch = ocs::tom::ListPtr<ocs::tom::OR>::from_typed(*order_list);
      *order_list = nullptr;
      orders->numberSendOrders += static_cast<uint32_t>(batch->size());
      orders->numberSendPackages++;
      // the priority orders per kind, counted before the request takes the batch over (CS-913)
      std::array<uint32_t, ocs::PRIORITY_ORDER_KINDS> priority_orders{};
      ocs_order_count_priority(priority_orders, ocs::tom::ConstList<ocs::tom::OR>(*batch));

      /*
       * the request takes the batch over, which saves a copy operation; order_list is nullptr afterwards
       */
      order_id = gdi_multi->request(answer_list, ocs::gdi::Mode::SEND, ocs::gdi::Target::ORDER_LIST,
                                    ocs::gdi::Command::ADD, ocs::gdi::SubCommand::NONE, std::move(batch));

      if (order_id != -1) {
         for (std::size_t kind = 0; kind < ocs::PRIORITY_ORDER_KINDS; ++kind) {
            orders->priorityOrders.sent[kind] += priority_orders[kind];
         }
         sge_sl_insert(Master_Request_Queue.request_list, gdi_multi, SGE_SL_BACKWARD);
      } else {
         answer_list_log(answer_list, false, false);
         delete gdi_multi;
         ret = false;
      }
   } else {
      answer_list_add(answer_list, MSG_SGETEXT_NOMEM, STATUS_EMALLOC, ANSWER_QUALITY_ERROR);
      ret = false;
   }
   DRETURN(ret);
}

/** @brief Wait until qmaster has applied everything sent so far
 *
 * The scheduler works from a snapshot, so it must not start the next run until
 * its previous decisions are in the master lists - otherwise it would schedule
 * against state it has already changed.
 *
 * @param answer_list receives messages for the caller
 * @return true when every outstanding request was applied
 */
bool
sge_schedd_block_until_orders_processed(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   bool ret = true;
   sge_sl_elem_t *next_elem = nullptr;
   sge_sl_elem_t *current_elem = nullptr;

   /*
    * wait till all GDI order requests are finished
    */
   sge_sl_elem_next(Master_Request_Queue.request_list, &next_elem, SGE_SL_FORWARD);
   while ((current_elem = next_elem) != nullptr) {
      auto *gdi_multi = static_cast<ocs::gdi::Request *>(sge_sl_elem_data(current_elem));
      ocs::tom::ListPtr<ocs::tom::AN> request_answer_list;
      // an order request answers with no objects
      ocs::tom::ListPtr<ocs::tom::OR> no_objects;

      /* get next element, dechain current and destroy it */
      sge_sl_elem_next(Master_Request_Queue.request_list, &next_elem, SGE_SL_FORWARD);
      sge_sl_dechain(Master_Request_Queue.request_list, current_elem);
      sge_sl_elem_destroy(&current_elem, nullptr);

      /*
       * wait for answer. this call might block if the request
       * has not been handled by any worker until now
       */
      gdi_multi->wait();

      /*
       * now we have an answer. is it positive?
       */
      int order_id = 0;
      gdi_multi->get_response(&request_answer_list, ocs::gdi::Command::ADD, ocs::gdi::SubCommand::NONE,
                              ocs::gdi::Target::ORDER_LIST, order_id, no_objects);
      if (request_answer_list != nullptr) {
         answer_list_log(&request_answer_list, false, false);
         ret = false;
      }

      /*
       * memory cleanup
       */
      request_answer_list.reset();
      delete gdi_multi;
   }
   DRETURN(ret);
}
