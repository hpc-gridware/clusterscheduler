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
 * @brief The copies of objects the event master builds event payloads from
 *
 * Internal to the event master (libs/evm); in a header of its own so that the module tests can check which
 * fields a modify event leaves out and that the object is unchanged afterwards (CS-913).
 */

#include <type_traits>
#include <utility>

#include "sgeobj/sge_event.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FieldTraits.h"
#include "tom/ocs_List.h"
#include "tom/ocs_ListCore.h"
#include "tom/ocs_Raw.h"

/**
 * @brief What every event payload copy passes for lCopyElemHash()'s last argument
 *
 * CS-2634. A field marked #MT_NO_TRANSFER holds state that is meaningful only
 * in the process that built it, so it must not travel as event payload either.
 * The copy that builds the payload is told to leave such a field at what
 * lCreateElem() gave it, which costs nothing: the copy walks the whole object
 * anyway, and a marked sub-list is not even descended into.
 *
 * Doing it here rather than per subscriber means the value is never copied at
 * all. The packing layer honours the property on its own, but that only covers
 * the subscribers that go over the wire - the qmaster's own mirrors of the
 * derived data stores never pack, and would otherwise receive a copy of a value
 * that the receiving side discards in favour of its own.
 *
 * Every place that builds an event payload has to pass this. There are two:
 * ocs_event_payload_clone() in this header, which sge_add_event() and
 * sge_add_list_event() copy their objects with, and total_update_event() in
 * sge_event_master.cc.
 */
inline constexpr bool SKIP_NO_TRANSFER = true;

/**
 * @brief Copy an object for an event payload
 *
 * The copy every event payload is built with: hashable and without the fields marked #MT_NO_TRANSFER
 * (#SKIP_NO_TRANSFER). The typed handles have no clone() without these fields, so the copy of the list core is
 * taken over; it has the type of the original.
 *
 * The copy and all its sub-lists are hashable (CS-3783): one internal subscriber, the scheduler's mirror among
 * them, takes the payload over instead of a copy (CS-3247), and keyed lookups in its sub-lists, such as the
 * resolved hosts of a host group, must not become linear searches. The tables are built by the first lookup
 * only, so a payload that is packed for an external client costs no table.
 *
 * Hot path: no DENTER.
 *
 * @tparam T the object type
 * @param element the object, not an empty handle
 * @return the copy, owned by the caller
 */
template <ocs::tom::ObjectType T>
ocs::tom::ElementPtr<T>
ocs_event_payload_clone(const ocs::tom::ConstElement<T> element) {
   return ocs::tom::ElementPtr<T>::from_typed(ocs::tom::copy_elem(element.raw(), true, SKIP_NO_TRANSFER));
}

/**
 * @brief Take the content of a list or object field out of an object, for an event payload copy without it
 *
 * Hot path: no DENTER.
 *
 * @tparam F the list or object field
 * @param element the object; it must hold a list field, a reduced object may lack an object field
 * @return the sub-list or sub-object the field held, free and owned by the caller; the field holds none
 *         afterwards; empty for an object field the reduced object lacks
 */
template <auto F>
auto
ocs_event_payload_take_field(const ocs::tom::Element<typename ocs::tom::FieldTraits<F>::Type> element) {
   using Sub = typename ocs::tom::FieldTraits<F>::Sub;
   if constexpr (ocs::tom::FieldTraits<F>::type == ocs::tom::FieldType::List) {
      return element.template exchange<F>(ocs::tom::ListPtr<Sub>());
   } else {
      static_assert(ocs::tom::FieldTraits<F>::type == ocs::tom::FieldType::Object, "a list or object field");
      // a reduced object without the field has nothing to leave out
      return element.template has<F>() ? element.template take<F>() : ocs::tom::ElementPtr<Sub>();
   }
}

/**
 * @brief Put the content of a list or object field back that ocs_event_payload_take_field() took out
 *
 * Hot path: no DENTER.
 *
 * @tparam F the list or object field
 * @tparam Held the owner of the sub-list or sub-object, deduced
 * @param element the object; its field holds none
 * @param held the sub-list or sub-object; the field takes it over
 */
template <auto F, typename Held>
void
ocs_event_payload_put_back_field(const ocs::tom::Element<typename ocs::tom::FieldTraits<F>::Type> element,
                                 Held &&held) {
   if constexpr (ocs::tom::FieldTraits<F>::type == ocs::tom::FieldType::List) {
      static_cast<void>(element.template exchange<F>(std::forward<Held>(held)));
   } else if (element.template has<F>()) {
      element.template set<F>(std::forward<Held>(held));
   }
}

/**
 * @brief Copy an object for an event payload, leaving out the content of some list or object fields
 *
 * The sub-lists and sub-objects are taken out of the object for the copy and put back afterwards, also when the
 * copy fails, so the object is unchanged when the function returns; the copy holds the fields empty. A modify
 * event of a job, a cluster queue or an array task does not carry what its own events deliver: the array
 * tasks, queue instances and parallel tasks, and the job urgency and task tickets (CS-913).
 *
 * Hot path: no DENTER.
 *
 * @tparam F the first field left out, a list or object field
 * @tparam Fs further fields of the same object type left out
 * @param element the object, not an empty handle; it must hold the list fields
 * @return the copy, owned by the caller
 */
template <auto F, auto... Fs>
ocs::tom::ElementPtr<typename ocs::tom::FieldTraits<F>::Type>
ocs_event_payload_clone_without(const ocs::tom::Element<typename ocs::tom::FieldTraits<F>::Type> element) {
   using T = typename ocs::tom::FieldTraits<F>::Type;
   static_assert((std::is_same_v<T, typename ocs::tom::FieldTraits<Fs>::Type> && ...),
                 "all fields belong to one object type");

   auto held = ocs_event_payload_take_field<F>(element);
   ocs::tom::ElementPtr<T> copy;
   try {
      if constexpr (sizeof...(Fs) == 0) {
         copy = ocs_event_payload_clone<T>(element);
      } else {
         copy = ocs_event_payload_clone_without<Fs...>(element);
      }
   } catch (...) {
      ocs_event_payload_put_back_field<F>(element, std::move(held));
      throw;
   }
   ocs_event_payload_put_back_field<F>(element, std::move(held));
   return copy;
}

/**
 * @brief Remove the tickets of the granted queue instances from the payload copy of an array task
 *
 * The tickets of a granted queue instance (JG_tickets) travel with sgeE_JOB_TICKETS_MOD like the task tickets,
 * so the modify event of the task leaves them out as it leaves out JAT_tickets (CS-3330). The copy is changed,
 * the object it was made from is not.
 *
 * Hot path: no DENTER.
 *
 * @param copy the payload copy of the array task, not an empty handle
 */
inline void
ocs_event_payload_strip_queue_tickets(const ocs::tom::Element<ocs::tom::JAT> copy) {
   if (!copy.has<JAT_granted_destin_identifier_list>()) {
      return;
   }
   for (const auto granted : copy.get<JAT_granted_destin_identifier_list>()) {
      if (granted.has<JG_tickets>() && granted.get<JG_tickets>()) {
         granted.set<JG_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>());
      }
   }
}

/**
 * @brief Copy an object for the payload of an event of a given type
 *
 * The modify events of jobs, cluster queues and array tasks leave out the sub-list that has events of its own
 * (array tasks, queue instances, parallel tasks), the modify events of jobs and array tasks also the job urgency
 * and the task tickets, which have events of their own (sgeE_JOB_URGENCY_MOD, sgeE_JOB_TICKETS_MOD, CS-913);
 * the modify event of an array task also the tickets of its granted queue instances, which travel with
 * sgeE_JOB_TICKETS_MOD (CS-3330); every other event carries the whole object, the add and list events the start
 * state of the sub-objects.
 *
 * Hot path: no DENTER.
 *
 * @tparam T the object type
 * @param type the event type
 * @param element the object, not an empty handle
 * @return the copy, owned by the caller
 */
template <ocs::tom::ObjectType T>
ocs::tom::ElementPtr<T>
ocs_event_payload_copy(const ev_event type, const ocs::tom::Element<T> element) {
   if constexpr (std::is_same_v<T, ocs::tom::JB>) {
      if (type == sgeE_JOB_MOD) {
         // the template (JB_ja_template) keeps its tickets: it is not a task of its own and has no tickets event
         // of its own when it changes with the job, so the job modify event delivers them (CS-913)
         return ocs_event_payload_clone_without<JB_ja_tasks, JB_urgency>(element);
      }
   } else if constexpr (std::is_same_v<T, ocs::tom::CQ>) {
      if (type == sgeE_CQUEUE_MOD) {
         return ocs_event_payload_clone_without<CQ_qinstances>(element);
      }
   } else if constexpr (std::is_same_v<T, ocs::tom::JAT>) {
      if (type == sgeE_JATASK_MOD) {
         auto copy = ocs_event_payload_clone_without<JAT_task_list, JAT_tickets>(element);
         ocs_event_payload_strip_queue_tickets(*copy);
         return copy;
      }
   }
   return ocs_event_payload_clone<T>(element);
}
