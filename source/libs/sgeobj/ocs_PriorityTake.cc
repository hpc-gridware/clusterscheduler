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
 * @brief qmaster takes the job urgency and the task tickets of a scheduler order over only on a visible change
 */

#include <cstring>
#include <utility>

#include "sgeobj/ocs_PriorityKey.h"
#include "sgeobj/ocs_PriorityTake.h"
#include "tom/ocs_List.h"

/**
 * @brief Take a new job urgency over into a job if it shows other values than the one held
 *
 * With a visible change, or a change to or from exact zero (see ocs_priority_urgency_visibly_equal()), the new
 * sub-object replaces the job's (JB_urgency) and the caller sends the event.
 * Without one the job keeps the values it holds, so what qmaster holds and what the event clients got with
 * the last event stay the same.
 *
 * @param job the job
 * @param urgency the new urgency; an empty handle has the values 0
 * @return true if the job took the new urgency and the event is to be sent
 */
bool
ocs_priority_take_urgency(const ocs::tom::Element<ocs::tom::JB> job, ocs::tom::ElementPtr<ocs::tom::JUR> urgency) {
   ocs::tom::ConstElement<ocs::tom::JUR> fresh;
   if (urgency) {
      fresh = *urgency;
   }
   if (ocs_priority_urgency_visibly_equal(job.get<JB_urgency>(), fresh)) {
      return false;
   }
   job.set<JB_urgency>(urgency ? std::move(urgency) : ocs::tom::ElementPtr<ocs::tom::JUR>::create());
   return true;
}

/**
 * @brief Take new tickets over into an array task or a template if they show other values than the ones held
 *
 * With a visible change, or a change to or from exact zero (see ocs_priority_tickets_visibly_equal()), the new
 * sub-object replaces the task's (JAT_tickets) and the caller sends the event.
 * Without one the task keeps the values it holds, so what qmaster holds and what the event clients got with
 * the last event stay the same.
 *
 * @param ja_task the array task or the template
 * @param tickets the new tickets; an empty handle has the values 0
 * @return true if the task took the new tickets and the event is to be sent
 */
bool
ocs_priority_take_tickets(const ocs::tom::Element<ocs::tom::JAT> ja_task,
                          ocs::tom::ElementPtr<ocs::tom::JTIX> tickets) {
   ocs::tom::ConstElement<ocs::tom::JTIX> fresh;
   if (tickets) {
      fresh = *tickets;
   }
   if (ocs_priority_tickets_visibly_equal(ja_task.get<JAT_tickets>(), fresh)) {
      return false;
   }
   ja_task.set<JAT_tickets>(tickets ? std::move(tickets) : ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
   return true;
}

/**
 * @brief Take new tickets over into a granted queue instance if they show other values than the ones held
 *
 * The rule of ocs_priority_take_tickets() for the tickets of a granted queue instance (JG_tickets): with a
 * visible change, or a change to or from exact zero, the new sub-object replaces the one held and the caller
 * sends the tickets event of the task (CS-3330).
 *
 * @param granted the granted queue instance
 * @param tickets the new tickets; an empty handle has the values 0
 * @return true if the queue instance took the new tickets and the event is to be sent
 */
bool
ocs_priority_take_queue_tickets(const ocs::tom::Element<ocs::tom::JG> granted,
                                ocs::tom::ElementPtr<ocs::tom::JTIX> tickets) {
   ocs::tom::ConstElement<ocs::tom::JTIX> fresh;
   if (tickets) {
      fresh = *tickets;
   }
   if (ocs_priority_tickets_visibly_equal(granted.get<JG_tickets>(), fresh)) {
      return false;
   }
   granted.set<JG_tickets>(tickets ? std::move(tickets) : ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
   return true;
}

/**
 * @brief Whether a granted queue instance of an array task holds tickets
 *
 * Hot path: decides whether the tickets event of the task needs a payload of its own (CS-3330).
 *
 * @param ja_task the array task or the template; a reduced one without the granted queue list has none
 * @return true if at least one granted queue instance holds a tickets sub-object
 */
bool
ocs_priority_has_queue_tickets(const ocs::tom::ConstElement<ocs::tom::JAT> ja_task) {
   if (!ja_task.has<JAT_granted_destin_identifier_list>()) {
      return false;
   }
   for (const auto granted : ja_task.get<JAT_granted_destin_identifier_list>()) {
      if (granted.has<JG_tickets>() && granted.get<JG_tickets>()) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Build the payload of sgeE_JOB_TICKETS_MOD for an array task whose granted queue instances hold tickets
 *
 * The payload is a copy of the task tickets (JAT_tickets; the values 0 if the task has none) that carries the
 * tickets of every granted queue instance holding them in JTIX_queues, each entry named by its queue instance
 * (JTIX_qname). ocs_priority_apply_tickets_payload() takes it apart again on the receiving side (CS-3330).
 *
 * @param ja_task the array task
 * @return the payload, owned by the caller
 * @throw ocs::RuntimeException if there is no memory
 */
ocs::tom::ElementPtr<ocs::tom::JTIX>
ocs_priority_tickets_payload(const ocs::tom::ConstElement<ocs::tom::JAT> ja_task) {
   const auto task_tickets = ja_task.get<JAT_tickets>();
   auto payload = task_tickets ? task_tickets.clone() : ocs::tom::ElementPtr<ocs::tom::JTIX>::create();
   if (!ja_task.has<JAT_granted_destin_identifier_list>()) {
      return payload;
   }
   ocs::tom::ListPtr<ocs::tom::JTIX> queues;
   for (const auto granted : ja_task.get<JAT_granted_destin_identifier_list>()) {
      if (!granted.has<JG_tickets>()) {
         continue;
      }
      if (const auto queue_tickets = granted.get<JG_tickets>(); queue_tickets) {
         auto entry = queue_tickets.clone();
         entry->set<JTIX_qname>(granted.get<JG_qname>());
         if (!queues) {
            queues = ocs::tom::ListPtr<ocs::tom::JTIX>::create("queue tickets", ocs::tom::Hashing::Off);
         }
         queues->push_back(std::move(entry));
      }
   }
   if (queues) {
      payload->set<JTIX_queues>(std::move(queues));
   }
   return payload;
}

/**
 * @brief Take the tickets of the granted queue instances out of an array task
 *
 * Every granted queue instance holding a tickets sub-object (JG_tickets) gives it up; the list holds them,
 * each named by its queue instance (JTIX_qname). The mirror keeps them so across a modify event of the task,
 * which does not carry them (CS-3330).
 *
 * @param ja_task the array task; a reduced one without the granted queue list gives nothing
 * @return the tickets of the queue instances, owned by the caller; empty if no queue instance held any
 * @throw ocs::RuntimeException if there is no memory
 */
ocs::tom::ListPtr<ocs::tom::JTIX>
ocs_priority_take_queue_tickets_list(const ocs::tom::Element<ocs::tom::JAT> ja_task) {
   ocs::tom::ListPtr<ocs::tom::JTIX> queues;
   if (!ja_task.has<JAT_granted_destin_identifier_list>()) {
      return queues;
   }
   for (const auto granted : ja_task.get<JAT_granted_destin_identifier_list>()) {
      if (!granted.has<JG_tickets>() || !granted.get<JG_tickets>()) {
         continue;
      }
      auto entry = granted.take<JG_tickets>();
      entry->set<JTIX_qname>(granted.get<JG_qname>());
      if (!queues) {
         queues = ocs::tom::ListPtr<ocs::tom::JTIX>::create("queue tickets", ocs::tom::Hashing::Off);
      }
      queues->push_back(std::move(entry));
   }
   return queues;
}

/**
 * @brief Put the tickets of the granted queue instances into an array task
 *
 * Every granted queue instance that holds the field gets the entry of @p queues named after it (JTIX_qname),
 * or no tickets sub-object if there is none: the list is the complete state of the queue instance tickets.
 * The entries lose their name on the way in. Entries without a queue instance of their name are freed with
 * the list (CS-3330). The entries are expected in the order of the granted queue list, as
 * ocs_priority_tickets_payload() and ocs_priority_take_queue_tickets_list() build them, which makes the
 * function linear in the number of queue instances; another order is searched for and costs more.
 *
 * @param ja_task the array task; a reduced one without the granted queue list is left alone
 * @param queues the tickets of the queue instances, taken over; may be empty
 */
void
ocs_priority_put_queue_tickets(const ocs::tom::Element<ocs::tom::JAT> ja_task,
                               ocs::tom::ListPtr<ocs::tom::JTIX> queues) {
   if (!ja_task.has<JAT_granted_destin_identifier_list>()) {
      return;
   }
   for (const auto granted : ja_task.get<JAT_granted_destin_identifier_list>()) {
      if (!granted.has<JG_tickets>()) {
         continue;
      }
      ocs::tom::ElementPtr<ocs::tom::JTIX> entry;
      if (queues && !queues->empty()) {
         // the payload lists the queue instances in the order of the granted queue list, and every entry taken
         // leaves the list: the entry of this queue instance is the first one, unless the order differs or the
         // queue instance has no entry; only then the list is searched
         const char *const qname = granted.get<JG_qname>();
         auto found = queues->front();
         const char *const front_qname = found.get<JTIX_qname>();
         if (qname == nullptr || front_qname == nullptr || std::strcmp(qname, front_qname) != 0) {
            found = queues->find_first<JTIX_qname>(qname);
         }
         if (found) {
            entry = queues->extract(found);
            entry->set<JTIX_qname>(nullptr);
         }
      }
      granted.set<JG_tickets>(std::move(entry));
   }
}

/**
 * @brief Apply the payload of sgeE_JOB_TICKETS_MOD to an array task or a template
 *
 * The tickets of the granted queue instances (JTIX_queues) go into the granted queue instances, see
 * ocs_priority_put_queue_tickets(); the rest replaces the task tickets (JAT_tickets). A payload without
 * JTIX_queues leaves the queue instances without tickets, as qmaster sends one only when no queue instance
 * of the task holds them (CS-3330).
 *
 * @param ja_task the array task or the template; it must hold JAT_tickets
 * @param tickets the payload, taken over; an empty handle has the values 0
 * @throw ocs::RuntimeException if there is no memory
 */
void
ocs_priority_apply_tickets_payload(const ocs::tom::Element<ocs::tom::JAT> ja_task,
                                   ocs::tom::ElementPtr<ocs::tom::JTIX> tickets) {
   ocs::tom::ListPtr<ocs::tom::JTIX> queues;
   if (tickets && tickets->get<JTIX_queues>()) {
      queues = tickets->exchange<JTIX_queues>(ocs::tom::ListPtr<ocs::tom::JTIX>());
   }
   ocs_priority_put_queue_tickets(ja_task, std::move(queues));
   // the old sub-object is freed with the replacement
   ja_task.set<JAT_tickets>(std::move(tickets));
}
