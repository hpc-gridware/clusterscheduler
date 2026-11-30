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
 * @brief The orders the scheduler sends back to qmaster
 */
#include <stdio.h>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_order.h"
#include "sgeobj/sge_mesobj.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_ja_task.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_MES.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_OR.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_OQ.h"
#include "tom/ocs_List.h"

#include "evc/sge_event_client.h"

#include "sge_orders.h"
#include "schedd_message.h"

#include "msg_schedd.h"

/**
 * @brief Retrieves the messages and generates an order out
 *
 * retrieves all messages, puts them into an order package, and frees the
 * orginal messages. It also returns the number of global and job messages.
 *
 * @param[in,out] or_list the order list to which the message order is added; created if it is empty
 * @param[out] global_mes_count global message count
 * @param[out] job_mes_count job message count
 *
 * @note MT-NOTE: sge_add_schedd_info() is not MT safe
 */
void sge_add_schedd_info(ocs::tom::ListPtr<ocs::tom::OR> &or_list, int *global_mes_count, int *job_mes_count) {
   DENTER(TOP_LAYER);

   auto sme = schedd_mes_obtain_package(global_mes_count, job_mes_count);

   if (!sme || (sme->get<SME_message_list>().empty() && sme->get<SME_global_message_list>().empty())) {
      DRETURN_VOID;
   }

   /* create orders list if not existent */
   if (!or_list) {
      or_list = ocs::tom::ListPtr<ocs::tom::OR>::create("orderlist");
   }

   /* build order */
   auto ep=ocs::tom::ElementPtr<ocs::tom::OR>::create();

   auto jlist = ocs::tom::ListPtr<ocs::tom::SME>::create("");
   jlist->push_back(std::move(sme));
   ep->set<OR_joker>(std::move(jlist));

   ep->set<OR_type>(ORT_job_schedd_info);
   or_list->push_back(std::move(ep));

   DRETURN_VOID;
}

/**
 * @brief Copy a sub-object for an order, or create one with the values 0 for an empty handle
 * @tparam T the object type of the sub-object, JUR or JTIX
 * @param sub_object the sub-object; may be empty
 * @return the copy or the new sub-object, owned by the caller
 */
template <ocs::tom::ObjectType T>
static ocs::tom::ElementPtr<T>
ocs_order_clone_or_zero(const ocs::tom::ConstElement<T> sub_object) {
   if (sub_object) {
      return sub_object.clone();
   }
   return ocs::tom::ElementPtr<T>::create();
}

/**
 * @brief Create a new order-list or add orders to an existing one
 *
 * - If the or_list is nullptr, a new one will be generated
 * - the ticket orders of a task (ORT_tickets, ORT_ptickets) carry a copy of the task's tickets (OR_tickets),
 *   ORT_tickets also whether the execution daemons get the new tickets (OR_update_execd); they carry neither
 *   the urgency of the job nor granted resources. The urgency of a job goes once per job and run with
 *   ocs_order_create_job_priority() (CS-913)
 * - ORT_clear_pri_info addresses one enrolled task (@p ja_task), whose tickets qmaster resets (CS-913)
 *
 * @param[in,out] or_list the order list; created if it is empty, freed and emptied if @p job is empty
 * @param type order type
 * @param job job
 * @param ja_task the array task the order is for; may be empty for orders that address only the job
 * @param granted granted queue list
 * @param update_execd should the execd get new ticket values?
 *
 * @note MT-NOTE: sge_create_orders() is MT safe
 */
void sge_create_orders(ocs::tom::ListPtr<ocs::tom::OR> &or_list, const uint32_t type,
                       const ocs::tom::ConstElement<ocs::tom::JB> job,
                       const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                       const ocs::tom::ConstList<ocs::tom::JG> granted, const bool update_execd) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::OQ> ql;
   uint32_t qslots;

   if (job == nullptr) {
      or_list.reset();
      DRETURN_VOID;
   }

   /* create orders list if not existent */
   if (!or_list) {
      or_list = ocs::tom::ListPtr<ocs::tom::OR>::create("orderlist");
   }

   /* build sublist of granted */
   if (update_execd) {
      for (const auto gel : granted) {
         qslots = gel.get<JG_slots>();
         if (qslots) { /* ignore Qs with slots==0 */
            auto ep2 = ocs::tom::ElementPtr<ocs::tom::OQ>::create();
            ep2->set<OQ_slots>(qslots);
            ep2->set<OQ_binding_to_use>(gel.get<JG_binding_to_use>().clone("binding_to_use"));
            ep2->set<OQ_dest_queue>(gel.get<JG_qname>());
            ep2->set<OQ_dest_version>(gel.get<JG_qversion>());
            ep2->set<OQ_ticket>(gel.get<JG_ticket>());
            ep2->set<OQ_oticket>(gel.get<JG_oticket>());
            ep2->set<OQ_fticket>(gel.get<JG_fticket>());
            ep2->set<OQ_sticket>(gel.get<JG_sticket>());
            if (ql == nullptr) {
               ql = ocs::tom::ListPtr<ocs::tom::OQ>::create("orderlist");
            }
            ql->push_back(std::move(ep2));
         }
      }
   }

   /* build order */
   auto ep=ocs::tom::ElementPtr<ocs::tom::OR>::create();

   if(ja_task != nullptr) {
      ep->set<OR_ticket>(ocs_ja_task_get_tickets<JTIX_tix>(ja_task));
      ep->set<OR_ntix>(ocs_ja_task_get_tickets<JTIX_ntix>(ja_task));
      ep->set<OR_prio>(ocs_ja_task_get_tickets<JTIX_prio>(ja_task));
   }

   if (type == ORT_tickets || type == ORT_ptickets) {
      // the ticket orders of a task carry its tickets (CS-913); a task without them sends the values 0, so
      // qmaster always takes over a complete set
      ep->set<OR_tickets>(ocs_order_clone_or_zero(ja_task.get<JAT_tickets>()));
      if (type == ORT_tickets) {
         ep->set<OR_update_execd>(update_execd);
      }
   }

   ep->set<OR_type>(type);
   ep->set<OR_job_number>(job.get<JB_job_number>());
   ep->set<OR_job_version>(job.get<JB_version>());
   ep->set<OR_queuelist>(std::move(ql));

   if (ja_task != nullptr) {
      const char *s = nullptr;

      ep->set<OR_ja_task_number>(ja_task.get<JAT_task_number>());
      s = ja_task.get<JAT_granted_pe>();
      if (s != nullptr) {
         ep->set<OR_pe>(s);
      }

      /* RSMAP: copy from JAT_granted_resources_list
       * we can not lSwapList() it - it is still needed for debiting later;
       * qmaster never reads it from a ticket or reset order (CS-913)
       */
      if (type != ORT_tickets && type != ORT_ptickets && type != ORT_clear_pri_info) {
         ep->set<OR_granted_resources_list>(ja_task.get<JAT_granted_resources_list>().clone());
      }
   }

   or_list->push_back(std::move(ep));

   DRETURN_VOID;
}


/**
 * @brief Add the order for the priority values of a job: its urgency and the tickets of its template
 *
 * The order (ORT_ptickets) is the one order per job and scheduling run that carries the job urgency
 * (OR_urgency); it also carries the tickets of the job's template (OR_tickets) if asked to. A part that is
 * asked for with an empty handle goes out with the values 0, which is how the scheduler resets it. The order
 * addresses the template with its task number, or with task number 0 when the template is reset or not part
 * of the order (CS-913).
 *
 * @param[in,out] or_list the order list; created if it is empty
 * @param job the job (its number and version address the order)
 * @param urgency the urgency to send; std::nullopt sends none, an empty handle the values 0
 * @param template_task the template whose tickets to send; std::nullopt sends none, an empty handle the
 *                      values 0 for the template
 */
void
ocs_order_create_job_priority(ocs::tom::ListPtr<ocs::tom::OR> &or_list, const ocs::tom::ConstElement<ocs::tom::JB> job,
                              const std::optional<ocs::tom::ConstElement<ocs::tom::JUR>> urgency,
                              const std::optional<ocs::tom::ConstElement<ocs::tom::JAT>> template_task) {
   DENTER(TOP_LAYER);

   if (!or_list) {
      or_list = ocs::tom::ListPtr<ocs::tom::OR>::create("orderlist");
   }

   auto order = ocs::tom::ElementPtr<ocs::tom::OR>::create();
   order->set<OR_type>(ORT_ptickets);
   order->set<OR_job_number>(job.get<JB_job_number>());
   order->set<OR_job_version>(job.get<JB_version>());
   if (urgency) {
      order->set<OR_urgency>(ocs_order_clone_or_zero(*urgency));
   }
   if (template_task) {
      const auto tickets =
         *template_task ? template_task->get<JAT_tickets>() : ocs::tom::ConstElement<ocs::tom::JTIX>();
      order->set<OR_tickets>(ocs_order_clone_or_zero(tickets));
      if (*template_task) {
         order->set<OR_ja_task_number>(template_task->get<JAT_task_number>());
         order->set<OR_ticket>(ocs_ja_task_get_tickets<JTIX_tix>(*template_task));
         order->set<OR_ntix>(ocs_ja_task_get_tickets<JTIX_ntix>(*template_task));
         order->set<OR_prio>(ocs_ja_task_get_tickets<JTIX_prio>(*template_task));
      }
   }
   or_list->push_back(std::move(order));

   DRETURN_VOID;
}

/**
 * @brief The priority order kind of an order, for the counters of a scheduling run
 * @param order the order
 * @return the kind, std::nullopt for an order that is no priority order (start, configuration, ...)
 */
std::optional<ocs::PriorityOrder>
ocs_order_priority_kind(const ocs::tom::ConstElement<ocs::tom::OR> order) {
   switch (order.get<OR_type>()) {
      case ORT_tickets:
         return ocs::PriorityOrder::Tickets;
      case ORT_ptickets:
         return order.get<OR_urgency>() ? ocs::PriorityOrder::Job : ocs::PriorityOrder::PendingTickets;
      case ORT_clear_pri_info:
         return ocs::PriorityOrder::Clear;
      default:
         return std::nullopt;
   }
}

/**
 * @brief Count one order in the per-kind counters of the priority orders; other orders are not counted
 * @param counters the counters, indexed by ocs::PriorityOrder
 * @param order the order
 */
void
ocs_order_count_priority(std::array<std::uint32_t, ocs::PRIORITY_ORDER_KINDS> &counters,
                         const ocs::tom::ConstElement<ocs::tom::OR> order) {
   if (const auto kind = ocs_order_priority_kind(order); kind) {
      ++counters[static_cast<std::size_t>(*kind)];
   }
}

/**
 * @brief Count the orders of a list in the per-kind counters of the priority orders
 * @param counters the counters, indexed by ocs::PriorityOrder
 * @param order_list the orders; may be empty
 */
void
ocs_order_count_priority(std::array<std::uint32_t, ocs::PRIORITY_ORDER_KINDS> &counters,
                         const ocs::tom::ConstList<ocs::tom::OR> order_list) {
   for (const auto order : order_list) {
      ocs_order_count_priority(counters, order);
   }
}

/* CS-1239: create_delete_job_orders removed - the worker thread now buries
 * the finished job inline (sge_commit_job(COMMIT_ST_FINISHED_FAILED_EE)
 * books usage and buries the job in one step), so the scheduler no longer
 * needs to emit ORT_remove_job orders. */

