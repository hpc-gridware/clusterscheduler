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
 * @brief Copy the sub-object of an object field for an order, or create one with the values 0 if there is none
 *
 * A job without JB_urgency or an array task without JAT_tickets has the values 0 (CS-913); the ticket order
 * carries them explicitly, so qmaster can take the sub-object over as it is.
 *
 * @tparam F the object field, JB_urgency or JAT_tickets
 * @param element the job or the array task; it must hold the field
 * @return the copy or the new sub-object, owned by the caller
 */
template <auto F>
static ocs::tom::ElementPtr<typename ocs::tom::FieldTraits<F>::Sub>
ocs_order_clone_or_create(const ocs::tom::ConstElement<typename ocs::tom::FieldTraits<F>::Type> element) {
   using Sub = typename ocs::tom::FieldTraits<F>::Sub;
   if (const auto sub_object = element.template get<F>(); sub_object) {
      return sub_object.clone();
   }
   return ocs::tom::ElementPtr<Sub>::create();
}

/**
 * @brief Create a new order-list or add orders to an existing one
 *
 * - If the or_list is nullptr, a new one will be generated
 * - in case of a clear_pri order, the ja_task is important. If nullptr is put
 *   in for ja_task, only the pending tasks of the specified job are set to nullptr.
 *   If a ja_task is put in, all tasks of the job are set to nullptr
 * - the ticket orders (ORT_tickets, ORT_ptickets) carry copies of the job's urgency (OR_urgency) and of the
 *   task's tickets (OR_tickets), and ORT_tickets whether the execution daemons get the new tickets
 *   (OR_update_execd); they carry no granted resources (CS-913)
 *
 * @param[in,out] or_list the order list; created if it is empty, freed and emptied if @p job is empty
 * @param type order type
 * @param job job
 * @param ja_task ja_task ref or nullptr(there is only one case, where it can be nullptr)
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
      // the ticket orders carry the two sub-objects of the job and of the task (CS-913); a job or task without
      // one sends one with the values 0, so qmaster always takes over a complete set
      ep->set<OR_urgency>(ocs_order_clone_or_create<JB_urgency>(job));
      ep->set<OR_tickets>(ocs_order_clone_or_create<JAT_tickets>(ja_task));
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
       * qmaster never reads it from a ticket order (CS-913)
       */
      if (type != ORT_tickets && type != ORT_ptickets) {
         ep->set<OR_granted_resources_list>(ja_task.get<JAT_granted_resources_list>().clone());
      }
   }

   or_list->push_back(std::move(ep));

   DRETURN_VOID;
}


/* CS-1239: create_delete_job_orders removed - the worker thread now buries
 * the finished job inline (sge_commit_job(COMMIT_ST_FINISHED_FAILED_EE)
 * books usage and buries the job in one step), so the scheduler no longer
 * needs to emit ORT_remove_job orders. */

