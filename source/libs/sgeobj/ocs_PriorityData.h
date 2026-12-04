#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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
 * @brief Access to the urgency of a job (JB_urgency) and the tickets of an array task (JAT_tickets)
 *
 * The scheduler computes these values and sends them to qmaster with the ticket orders (CS-913).
 * They live in sub-objects, JUR in the job and JTIX in the array task. A job or task without
 * the sub-object has the values 0: the getters read 0 then, the setters create the sub-object
 * on demand, and the clear functions zero an existing sub-object without creating one.
 *
 * The tickets of a granted queue instance (JG_tickets) and of a queue of an order (OQ_tickets) use the
 * same sub-object type and the same rule (CS-3330).
 *
 * The element must hold the field: a reduced element without JB_urgency, JAT_tickets or JG_tickets makes
 * the accessors throw FieldException with reason AbsentField, as every typed accessor does.
 */

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"
#include "sgeobj/tom/ocs_tom_OQ.h"

/**
 * @brief Read an urgency value of a job
 * @tparam F the field of the job urgency, e.g. JUR_urg
 * @param job the job
 * @return the value, 0 if the job has no urgency sub-object
 */
template <JUR_Field F>
[[nodiscard]] double
ocs_job_get_urgency(const ocs::tom::ConstElement<ocs::tom::JB> job) {
   const auto urgency = job.get<JB_urgency>();
   return urgency ? urgency.template get<F>() : 0.0;
}

/**
 * @brief Set an urgency value of a job, creating the urgency sub-object if the job has none
 * @tparam F the field of the job urgency, e.g. JUR_urg
 * @param job the job
 * @param value the value
 */
template <JUR_Field F>
void
ocs_job_set_urgency(const ocs::tom::Element<ocs::tom::JB> job, const double value) {
   auto urgency = job.get<JB_urgency>();
   if (!urgency) {
      job.set<JB_urgency>(ocs::tom::ElementPtr<ocs::tom::JUR>::create());
      urgency = job.get<JB_urgency>();
   }
   urgency.template set<F>(value);
}

/**
 * @brief Set all urgency values of a job to 0; a job without the urgency sub-object stays without
 * @param job the job
 */
inline void
ocs_job_clear_urgency(const ocs::tom::Element<ocs::tom::JB> job) {
   if (const auto urgency = job.get<JB_urgency>(); urgency) {
      urgency.set<JUR_urg>(0.0);
      urgency.set<JUR_nurg>(0.0);
      urgency.set<JUR_rrcontr>(0.0);
      urgency.set<JUR_dlcontr>(0.0);
      urgency.set<JUR_wtcontr>(0.0);
   }
}

/**
 * @brief Read a ticket or priority value of an array task
 * @tparam F the field of the task tickets, e.g. JTIX_tix
 * @param ja_task the array task
 * @return the value, 0 if the task has no tickets sub-object
 */
template <JTIX_Field F>
[[nodiscard]] double
ocs_ja_task_get_tickets(const ocs::tom::ConstElement<ocs::tom::JAT> ja_task) {
   const auto tickets = ja_task.get<JAT_tickets>();
   return tickets ? tickets.template get<F>() : 0.0;
}

/**
 * @brief Set a ticket or priority value of an array task, creating the tickets sub-object if the task has none
 * @tparam F the field of the task tickets, e.g. JTIX_tix
 * @param ja_task the array task
 * @param value the value
 */
template <JTIX_Field F>
void
ocs_ja_task_set_tickets(const ocs::tom::Element<ocs::tom::JAT> ja_task, const double value) {
   auto tickets = ja_task.get<JAT_tickets>();
   if (!tickets) {
      ja_task.set<JAT_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
      tickets = ja_task.get<JAT_tickets>();
   }
   tickets.template set<F>(value);
}

/**
 * @brief Set all ticket and priority values of an array task to 0; a task without the tickets sub-object
 *        stays without
 * @param ja_task the array task
 */
inline void
ocs_ja_task_clear_tickets(const ocs::tom::Element<ocs::tom::JAT> ja_task) {
   if (const auto tickets = ja_task.get<JAT_tickets>(); tickets) {
      tickets.set<JTIX_tix>(0.0);
      tickets.set<JTIX_oticket>(0.0);
      tickets.set<JTIX_fticket>(0.0);
      tickets.set<JTIX_sticket>(0.0);
      tickets.set<JTIX_share>(0.0);
      tickets.set<JTIX_prio>(0.0);
      tickets.set<JTIX_ntix>(0.0);
   }
}

/**
 * @brief Read a ticket value of a granted queue instance
 * @tparam F the field of the tickets, JTIX_tix, JTIX_oticket, JTIX_fticket or JTIX_sticket
 * @param granted the granted queue instance
 * @return the value, 0 if the queue instance has no tickets sub-object
 */
template <JTIX_Field F>
[[nodiscard]] double
ocs_granted_queue_get_tickets(const ocs::tom::ConstElement<ocs::tom::JG> granted) {
   const auto tickets = granted.get<JG_tickets>();
   return tickets ? tickets.template get<F>() : 0.0;
}

/**
 * @brief Set a ticket value of a granted queue instance, creating the tickets sub-object if it has none
 * @tparam F the field of the tickets, JTIX_tix, JTIX_oticket, JTIX_fticket or JTIX_sticket
 * @param granted the granted queue instance
 * @param value the value
 */
template <JTIX_Field F>
void
ocs_granted_queue_set_tickets(const ocs::tom::Element<ocs::tom::JG> granted, const double value) {
   auto tickets = granted.get<JG_tickets>();
   if (!tickets) {
      granted.set<JG_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
      tickets = granted.get<JG_tickets>();
   }
   tickets.template set<F>(value);
}

/**
 * @brief Set the ticket values of a granted queue instance to 0; one without the tickets sub-object stays without
 * @param granted the granted queue instance
 */
inline void
ocs_granted_queue_clear_tickets(const ocs::tom::Element<ocs::tom::JG> granted) {
   if (const auto tickets = granted.get<JG_tickets>(); tickets) {
      tickets.set<JTIX_tix>(0.0);
      tickets.set<JTIX_oticket>(0.0);
      tickets.set<JTIX_fticket>(0.0);
      tickets.set<JTIX_sticket>(0.0);
   }
}

/**
 * @brief Read a ticket value of a queue of an order
 * @tparam F the field of the tickets, JTIX_tix, JTIX_oticket, JTIX_fticket or JTIX_sticket
 * @param order_queue the queue of the order
 * @return the value, 0 if the queue has no tickets sub-object
 */
template <JTIX_Field F>
[[nodiscard]] double
ocs_order_queue_get_tickets(const ocs::tom::ConstElement<ocs::tom::OQ> order_queue) {
   const auto tickets = order_queue.get<OQ_tickets>();
   return tickets ? tickets.template get<F>() : 0.0;
}
