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
 * @brief Unit tests for the priority data events sgeE_JOB_URGENCY_MOD and sgeE_JOB_TICKETS_MOD and their
 *        mirror callbacks in `libs/mir` (CS-913)
 *
 * The events are built as the event master builds them (a list with a copy of the sub-object), sent through a
 * pack buffer as on the wire, and applied with the job mirror callback to a master job list of the global data
 * store. The checks compare the packed bytes of the jobs with the expected state, so a change of any other field
 * of a job or task would show.
 */

#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

#include "uti/sge_dstring.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/ocs_PriorityTake.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Pack.h"

#include "mir/sge_ja_task_mirror.h"
#include "mir/sge_job_mirror.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

// event clients outside the source tree (the python bridge, gcs-qmon) take the event numbers from the enum: the
// priority data events follow the other job events, the events after them moved up by two
static_assert(sgeE_JOB_USAGE == 31 && sgeE_JOB_FINISH == 33, "the job events before the priority data events");
static_assert(sgeE_JOB_URGENCY_MOD == sgeE_JOB_FINISH + 1 && sgeE_JOB_TICKETS_MOD == sgeE_JOB_FINISH + 2 &&
              sgeE_JOB_SCHEDD_INFO_LIST == sgeE_JOB_FINISH + 3,
              "the priority data events follow sgeE_JOB_FINISH");
static_assert(sgeE_RL_MOD == 90 && sgeE_EVENTSIZE == sgeE_RL_MOD + 1, "the role events are the last ones");

namespace {
   constexpr uint32_t JOB_ID = 4711;         ///< the job of the master list
   constexpr uint32_t OTHER_JOB_ID = 42;     ///< a second job, which no event addresses
   constexpr uint32_t UNKNOWN_JOB_ID = 999;  ///< a job the master list does not hold

   /**
    * @brief The packed bytes of a copy of an element, for comparing two elements field by field
    *
    * The copy is packed, not the element itself: a copy carries the same values, but its lists may differ in
    * properties that are no values (e.g. the hashing of a list), which the pack format holds as well. Packing a
    * copy of both elements compares the values only.
    *
    * @tparam E the handle type, Element or ConstElement of any object type
    * @param element the element
    * @return the bytes
    */
   template <typename E>
   std::string
   ocs_test_bytes(const E &element) {
      const auto copy = element.clone();
      ocs::tom::PackBuffer buffer;
      copy->pack(buffer.raw());
      return {buffer.data(), buffer.size()};
   }

   /**
    * @brief An urgency sub-object with distinct values
    * @param base the value of JUR_urg, the others are derived from it
    * @return the sub-object
    */
   ocs::tom::ElementPtr<ocs::tom::JUR>
   ocs_test_urgency(const double base) {
      auto urgency = ocs::tom::ElementPtr<ocs::tom::JUR>::create();
      urgency->set<JUR_urg>(base);
      urgency->set<JUR_nurg>(base / 10000.0);
      urgency->set<JUR_rrcontr>(base + 1.0);
      urgency->set<JUR_dlcontr>(base + 2.0);
      urgency->set<JUR_wtcontr>(base + 3.0);
      return urgency;
   }

   /**
    * @brief A tickets sub-object with distinct values
    * @param base the value of JTIX_tix, the others are derived from it
    * @return the sub-object
    */
   ocs::tom::ElementPtr<ocs::tom::JTIX>
   ocs_test_tickets(const double base) {
      auto tickets = ocs::tom::ElementPtr<ocs::tom::JTIX>::create();
      tickets->set<JTIX_tix>(base);
      tickets->set<JTIX_oticket>(base + 1.0);
      tickets->set<JTIX_fticket>(base + 2.0);
      tickets->set<JTIX_sticket>(base + 3.0);
      tickets->set<JTIX_share>(base / 1000.0);
      tickets->set<JTIX_prio>(base / 10000.0);
      tickets->set<JTIX_ntix>(base / 100000.0);
      return tickets;
   }

   /**
    * @brief Build an event as the event master does and send it through a pack buffer
    *
    * The event carries a list with a copy of the sub-object, created with its descriptor, as
    * sge_add_event_for_client() builds it.
    *
    * @tparam T the object type of the sub-object, JUR or JTIX
    * @param type the event type
    * @param job_id the job number (ET_intkey)
    * @param ja_task_id the task number (ET_intkey2), 0 for a job event
    * @param payload the sub-object, or an empty handle for an event without objects
    * @return the event as the client unpacks it
    */
   template <ocs::tom::ObjectType T>
   ocs::tom::ElementPtr<ocs::tom::ET>
   ocs_test_event(const ev_event type, const uint32_t job_id, const uint32_t ja_task_id,
                  const ocs::tom::ConstElement<T> payload) {
      auto event = ocs::tom::ElementPtr<ocs::tom::ET>::create();
      event->set<ET_unique_id>(1);
      event->set<ET_number>(1);
      event->set<ET_type>(type);
      event->set<ET_intkey>(job_id);
      event->set<ET_intkey2>(ja_task_id);
      if (payload) {
         auto objects = ocs::tom::ListPtr<T>::create("Events", payload.descr(), ocs::tom::Hashing::Off);
         objects->push_back(payload.clone());
         event->set<ET_new_version>(std::move(objects));
      }

      ocs::tom::PackBuffer out;
      event->pack(out.raw());
      ocs::tom::PackBuffer in = ocs::tom::PackBuffer::reading(out.data(), out.size());
      return ocs::tom::ElementPtr<ocs::tom::ET>::unpack(in.raw());
   }

   /**
    * @brief Apply an event with the job mirror callback, as the mirror does for a job event
    * @param event the event
    * @return the result of the callback
    */
   sge_callback_result
   ocs_test_apply(const ocs::tom::ElementPtr<ocs::tom::ET> &event) {
      return job_update_master_list(nullptr, SGE_TYPE_JOB, SGE_EMA_MOD, *event, nullptr);
   }

   /**
    * @brief Fill the master job list: an array job with the tasks 1 and 2 enrolled and a template, and a
    *        second job
    *
    * Every task, the template and both jobs hold sub-objects with distinct values.
    *
    * @return the master job list
    */
   ocs::tom::List<ocs::tom::JB>
   ocs_test_setup_jobs() {
      ocs::DataStore::free_master_list(SGE_TYPE_JOB);
      const auto jobs = ocs::DataStore::master_list_create<SGE_TYPE_JOB>("test jobs");
      for (const uint32_t job_id : {JOB_ID, OTHER_JOB_ID}) {
         const auto job = jobs.emplace_back<JB_job_number>(job_id);
         job.set<JB_job_name>("priority");
         job.set<JB_priority>(1024);
         job.set<JB_urgency>(ocs_test_urgency(100.0 + job_id));
         const auto template_task = job.get_or_create<JB_ja_template>().emplace_back<JAT_task_number>(1);
         template_task.set<JAT_tickets>(ocs_test_tickets(10.0));
         for (const uint32_t task_id : {1u, 2u}) {
            const auto task = job.get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(task_id);
            task.set<JAT_status>(JRUNNING);
            task.set<JAT_tickets>(ocs_test_tickets(20.0 + task_id));
         }
      }
      return jobs;
   }

   /**
    * @brief The job of the master list with a job number
    * @param job_id the job number
    * @return the job, empty if the list holds none
    */
   ocs::tom::Element<ocs::tom::JB>
   ocs_test_job(const uint32_t job_id) {
      return ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().find_first<JB_job_number>(job_id);
   }

   /**
    * @brief Let a task run in granted queue instances, each with the tickets given for it (CS-3330)
    * @param task the array task
    * @param queues the queue instance names and the JTIX_tix base of their tickets, 0 for none
    */
   void
   ocs_test_grant(const ocs::tom::Element<ocs::tom::JAT> task,
                  const std::initializer_list<std::pair<const char *, double>> queues) {
      const auto granted = task.get_or_create<JAT_granted_destin_identifier_list>();
      for (const auto &[name, base] : queues) {
         const auto queue = granted.emplace_back<JG_qname>(name);
         if (base != 0.0) {
            queue.set<JG_tickets>(ocs_test_tickets(base));
         }
      }
   }

   /**
    * @brief The array task 2 of the job JOB_ID in the master list
    * @return the task
    */
   ocs::tom::Element<ocs::tom::JAT>
   ocs_test_task_2() {
      return ocs_test_job(JOB_ID).get<JB_ja_tasks>().find_first<JAT_task_number>(2);
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief The event texts name the new events with job and task [T01–T02]
 * @return nothing; CHECK records the results
 */
static void
test_event_text() {
   char buffer[256];
   dstring text;

   const auto urgency = ocs_test_urgency(1.0);
   const auto urgency_event =
      ocs_test_event<ocs::tom::JUR>(sgeE_JOB_URGENCY_MOD, JOB_ID, 0, *urgency);
   sge_dstring_init(&text, buffer, sizeof(buffer));
   const std::string urgency_text = event_text(*urgency_event, &text);
   CHECK(1, "the text of sgeE_JOB_URGENCY_MOD names the event and the job",
         urgency_text.find("JOB_URGENCY") != std::string::npos && urgency_text.find("4711") != std::string::npos);

   const auto tickets = ocs_test_tickets(1.0);
   const auto tickets_event =
      ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 2, *tickets);
   sge_dstring_init(&text, buffer, sizeof(buffer));
   const std::string tickets_text = event_text(*tickets_event, &text);
   CHECK(2, "the text of sgeE_JOB_TICKETS_MOD names the event, the job and the task",
         tickets_text.find("JOB_TICKETS") != std::string::npos &&
         tickets_text.find("4711.2") != std::string::npos);
}

/**
 * @brief sgeE_JOB_URGENCY_MOD exchanges the urgency of the job in place and nothing else [T03–T05]
 * @return nothing; CHECK records the results
 */
static void
test_urgency_event() {
   ocs_test_setup_jobs();
   const auto job_before = ocs_test_job(JOB_ID);
   const auto expected = job_before.clone();
   expected->set<JB_urgency>(ocs_test_urgency(5000.0));
   const std::string other_before = ocs_test_bytes(ocs_test_job(OTHER_JOB_ID));

   const auto payload = ocs_test_urgency(5000.0);
   const auto event = ocs_test_event<ocs::tom::JUR>(sgeE_JOB_URGENCY_MOD, JOB_ID, 0, *payload);
   const sge_callback_result result = ocs_test_apply(event);
   const auto job = ocs_test_job(JOB_ID);

   CHECK(3, "the event is applied and the job stays the same element of the master list",
         result == SGE_EMA_OK && job && job.raw() == job_before.raw());
   CHECK(4, "the job holds the new urgency values",
         ocs_job_get_urgency<JUR_urg>(job) == 5000.0 && ocs_job_get_urgency<JUR_nurg>(job) == 0.5 &&
         ocs_job_get_urgency<JUR_rrcontr>(job) == 5001.0 && ocs_job_get_urgency<JUR_dlcontr>(job) == 5002.0 &&
         ocs_job_get_urgency<JUR_wtcontr>(job) == 5003.0);
   CHECK(5, "nothing else of the job, its tasks or the other job changed",
         ocs_test_bytes(job) == ocs_test_bytes(*expected) &&
         ocs_test_bytes(ocs_test_job(OTHER_JOB_ID)) == other_before);
}

/**
 * @brief sgeE_JOB_TICKETS_MOD for an enrolled task exchanges the tickets of that task only [T06–T08]
 * @return nothing; CHECK records the results
 */
static void
test_tickets_event_enrolled() {
   ocs_test_setup_jobs();
   const auto job_before = ocs_test_job(JOB_ID);
   const auto task_before = job_before.get<JB_ja_tasks>().find_first<JAT_task_number>(2);
   const auto expected = job_before.clone();
   expected->get<JB_ja_tasks>().find_first<JAT_task_number>(2).set<JAT_tickets>(ocs_test_tickets(700.0));

   const auto payload = ocs_test_tickets(700.0);
   const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 2, *payload);
   const sge_callback_result result = ocs_test_apply(event);
   const auto job = ocs_test_job(JOB_ID);
   const auto task = job.get<JB_ja_tasks>().find_first<JAT_task_number>(2);

   CHECK(6, "the event is applied and the task stays the same element of the job",
         result == SGE_EMA_OK && task && task.raw() == task_before.raw());
   CHECK(7, "the task holds the new ticket values",
         ocs_ja_task_get_tickets<JTIX_tix>(task) == 700.0 && ocs_ja_task_get_tickets<JTIX_oticket>(task) == 701.0 &&
         ocs_ja_task_get_tickets<JTIX_fticket>(task) == 702.0 &&
         ocs_ja_task_get_tickets<JTIX_sticket>(task) == 703.0 && ocs_ja_task_get_tickets<JTIX_share>(task) == 0.7 &&
         ocs_ja_task_get_tickets<JTIX_prio>(task) == 0.07 && ocs_ja_task_get_tickets<JTIX_ntix>(task) == 0.007);
   CHECK(8, "nothing else changed: the other task, the template and the job urgency keep their values",
         ocs_test_bytes(job) == ocs_test_bytes(*expected));
}

/**
 * @brief sgeE_JOB_TICKETS_MOD for a task that is not enrolled, or task 0, goes to the template [T09–T11]
 * @return nothing; CHECK records the results
 */
static void
test_tickets_event_template() {
   ocs_test_setup_jobs();
   const auto expected = ocs_test_job(JOB_ID).clone();
   expected->get<JB_ja_template>().front().set<JAT_tickets>(ocs_test_tickets(800.0));

   const auto payload = ocs_test_tickets(800.0);
   const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 5, *payload);
   const sge_callback_result result = ocs_test_apply(event);
   const auto job = ocs_test_job(JOB_ID);

   CHECK(9, "the event for task 5, which is not enrolled, sets the tickets of the template",
         result == SGE_EMA_OK &&
         ocs_ja_task_get_tickets<JTIX_tix>(job.get<JB_ja_template>().front()) == 800.0 &&
         ocs_ja_task_get_tickets<JTIX_ntix>(job.get<JB_ja_template>().front()) == 0.008);
   CHECK(10, "nothing else changed: the enrolled tasks and the job urgency keep their values",
         ocs_test_bytes(job) == ocs_test_bytes(*expected));

   expected->get<JB_ja_template>().front().set<JAT_tickets>(ocs_test_tickets(900.0));
   const auto payload_0 = ocs_test_tickets(900.0);
   const auto event_0 = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 0, *payload_0);
   const sge_callback_result result_0 = ocs_test_apply(event_0);
   CHECK(11, "the event for task 0 sets the tickets of the template and nothing else",
         result_0 == SGE_EMA_OK && ocs_test_bytes(ocs_test_job(JOB_ID)) == ocs_test_bytes(*expected));
}

/**
 * @brief Both events for a job the mirror does not hold are accepted and change nothing [T12–T13]
 * @return nothing; CHECK records the results
 */
static void
test_unknown_job() {
   const auto jobs = ocs_test_setup_jobs();
   const std::string first_before = ocs_test_bytes(ocs_test_job(JOB_ID));
   const std::string other_before = ocs_test_bytes(ocs_test_job(OTHER_JOB_ID));

   const auto urgency = ocs_test_urgency(1.0);
   const auto urgency_event = ocs_test_event<ocs::tom::JUR>(sgeE_JOB_URGENCY_MOD, UNKNOWN_JOB_ID, 0, *urgency);
   const auto tickets = ocs_test_tickets(1.0);
   const auto tickets_event =
      ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, UNKNOWN_JOB_ID, 1, *tickets);
   const sge_callback_result urgency_result = ocs_test_apply(urgency_event);
   const sge_callback_result tickets_result = ocs_test_apply(tickets_event);

   CHECK(12, "the events for an unknown job are no error",
         urgency_result == SGE_EMA_OK && tickets_result == SGE_EMA_OK);
   CHECK(13, "the master list is unchanged",
         jobs.size() == 2 && ocs_test_bytes(ocs_test_job(JOB_ID)) == first_before &&
         ocs_test_bytes(ocs_test_job(OTHER_JOB_ID)) == other_before);
}

/**
 * @brief An event without a sub-object leaves the job or task without one, the values read 0 [T14]
 * @return nothing; CHECK records the results
 */
static void
test_event_without_payload() {
   ocs_test_setup_jobs();
   const auto expected = ocs_test_job(JOB_ID).clone();
   expected->set<JB_urgency>(ocs::tom::ElementPtr<ocs::tom::JUR>());
   expected->get<JB_ja_tasks>().find_first<JAT_task_number>(1).set<JAT_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>());

   const auto urgency_event = ocs_test_event<ocs::tom::JUR>(sgeE_JOB_URGENCY_MOD, JOB_ID, 0, nullptr);
   const auto tickets_event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 1, nullptr);
   const sge_callback_result urgency_result = ocs_test_apply(urgency_event);
   const sge_callback_result tickets_result = ocs_test_apply(tickets_event);
   const auto job = ocs_test_job(JOB_ID);

   CHECK(14, "the sub-objects are gone, the values read 0 and nothing else changed",
         urgency_result == SGE_EMA_OK && tickets_result == SGE_EMA_OK && !job.get<JB_urgency>() &&
         ocs_ja_task_get_tickets<JTIX_tix>(job.get<JB_ja_tasks>().find_first<JAT_task_number>(1)) == 0.0 &&
         ocs_test_bytes(job) == ocs_test_bytes(*expected));
}

/**
 * @brief Replace the master job list by one of a reduced layout, holding one job with the fields the layout has
 *
 * As a client with a what clause holds it. Every sub-object the layout has is filled with distinct values: the
 * urgency, the tasks 1 and 2 enrolled and a template, the latter with the full JAT layout unless
 * @p template_layout is given.
 *
 * @param layout the layout of the jobs
 * @param template_layout the layout of the template list, none for the full JAT layout
 * @return the job
 */
static ocs::tom::Element<ocs::tom::JB>
ocs_test_setup_reduced_job(const ocs::tom::Layout<ocs::tom::JB> layout,
                           const std::optional<ocs::tom::Layout<ocs::tom::JAT>> template_layout = std::nullopt) {
   ocs::DataStore::free_master_list(SGE_TYPE_JOB);
   static_cast<void>(ocs::DataStore::replace_master_list<SGE_TYPE_JOB>(
      ocs::tom::ListPtr<ocs::tom::JB>::create("test jobs", layout)));
   const auto jobs = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
   const auto job = jobs.emplace_back<JB_job_number>(JOB_ID);
   if (job.has<JB_urgency>()) {
      job.set<JB_urgency>(ocs_test_urgency(100.0));
   }
   if (job.has<JB_ja_template>()) {
      if (template_layout) {
         job.set<JB_ja_template>(ocs::tom::ListPtr<ocs::tom::JAT>::create("template", *template_layout));
      }
      const auto template_task = job.get_or_create<JB_ja_template>().emplace_back<JAT_task_number>(1);
      if (template_task.has<JAT_tickets>()) {
         template_task.set<JAT_tickets>(ocs_test_tickets(10.0));
      }
   }
   if (job.has<JB_ja_tasks>()) {
      for (const uint32_t task_id : {1u, 2u}) {
         const auto task = job.get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(task_id);
         task.set<JAT_tickets>(ocs_test_tickets(20.0 + task_id));
      }
   }
   return job;
}

/**
 * @brief The events are dropped for targets a reduced layout leaves out, the job stays byte-identical [T15–T18]
 *
 * A job without JB_urgency drops the urgency event; a template without JAT_tickets and a job without
 * JB_ja_template drop the tickets event for a task that is not enrolled; a job without JB_ja_tasks drops the
 * tickets event for a task number other than 0 and does not touch the template, as the task may be enrolled.
 *
 * @return nothing; CHECK records the results
 */
static void
test_reduced_layouts() {
   {
      const auto job = ocs_test_setup_reduced_job(ocs::tom::layout<JB_job_number, JB_ja_tasks, JB_ja_template>());
      const std::string before = ocs_test_bytes(job);
      const auto payload = ocs_test_urgency(5000.0);
      const auto event = ocs_test_event<ocs::tom::JUR>(sgeE_JOB_URGENCY_MOD, JOB_ID, 0, *payload);
      const sge_callback_result result = ocs_test_apply(event);
      CHECK(15, "a job without JB_urgency drops the urgency event without error and stays unchanged",
            result == SGE_EMA_OK && ocs_test_bytes(ocs_test_job(JOB_ID)) == before);
   }
   {
      const auto job = ocs_test_setup_reduced_job(
         ocs::tom::layout<JB_job_number, JB_ja_tasks, JB_ja_template, JB_urgency>(),
         ocs::tom::layout<JAT_task_number, JAT_status>());
      const std::string before = ocs_test_bytes(job);
      const auto payload = ocs_test_tickets(700.0);
      const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 5, *payload);
      const sge_callback_result result = ocs_test_apply(event);
      CHECK(16, "a template without JAT_tickets drops the event for a task not enrolled, the job stays unchanged",
            result == SGE_EMA_OK && ocs_test_bytes(ocs_test_job(JOB_ID)) == before);
   }
   {
      const auto job = ocs_test_setup_reduced_job(ocs::tom::layout<JB_job_number, JB_ja_tasks, JB_urgency>());
      const std::string before = ocs_test_bytes(job);
      const auto payload = ocs_test_tickets(700.0);
      const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 5, *payload);
      const sge_callback_result result = ocs_test_apply(event);
      CHECK(17, "a job without JB_ja_template drops the event for a task not enrolled, the job stays unchanged",
            result == SGE_EMA_OK && ocs_test_bytes(ocs_test_job(JOB_ID)) == before);
   }
   {
      const auto job = ocs_test_setup_reduced_job(ocs::tom::layout<JB_job_number, JB_ja_template, JB_urgency>());
      const std::string before = ocs_test_bytes(job);
      const auto payload = ocs_test_tickets(700.0);
      const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 1, *payload);
      const sge_callback_result result = ocs_test_apply(event);
      CHECK(18, "a job without JB_ja_tasks drops the event for task 1, the template keeps its tickets",
            result == SGE_EMA_OK && ocs_test_bytes(ocs_test_job(JOB_ID)) == before &&
            ocs_ja_task_get_tickets<JTIX_tix>(ocs_test_job(JOB_ID).get<JB_ja_template>().front()) == 10.0);
   }
}

/**
 * @brief A job modify event as the event master builds it keeps the urgency the mirror holds and takes the
 *        template tickets it carries [T19–T20]
 *
 * The event master leaves JB_urgency out of sgeE_JOB_MOD (the copy holds the field empty), because
 * sgeE_JOB_URGENCY_MOD delivers it, and keeps the template with its tickets: the template is not a task of its
 * own, the job modify event delivers it (CS-913).
 *
 * @return nothing; CHECK records the results
 */
static void
test_job_mod_keeps_urgency() {
   ocs_test_setup_jobs();
   const auto payload = ocs_test_job(JOB_ID).clone();
   // the event master's copy: no array tasks, no urgency; here with a changed priority and template tickets
   static_cast<void>(payload->exchange<JB_ja_tasks>(ocs::tom::ListPtr<ocs::tom::JAT>()));
   payload->set<JB_urgency>(ocs::tom::ElementPtr<ocs::tom::JUR>());
   payload->set<JB_priority>(2048);
   payload->get<JB_ja_template>().front().set<JAT_tickets>(ocs_test_tickets(900.0));
   const auto expected = ocs_test_job(JOB_ID).clone();
   expected->set<JB_priority>(2048);
   expected->get<JB_ja_template>().front().set<JAT_tickets>(ocs_test_tickets(900.0));

   // the job mirror resolves the category of a modified job in the master category list
   ocs::DataStore::free_master_list(SGE_TYPE_CATEGORY);
   static_cast<void>(ocs::DataStore::master_list_create<SGE_TYPE_CATEGORY>("test categories"));

   const auto event = ocs_test_event<ocs::tom::JB>(sgeE_JOB_MOD, JOB_ID, 0, *payload);
   const sge_callback_result result = ocs_test_apply(event);
   ocs::DataStore::free_master_list(SGE_TYPE_CATEGORY);
   const auto job = ocs_test_job(JOB_ID);

   CHECK(19, "the job keeps its urgency and its array tasks, the other fields come from the event",
         result == SGE_EMA_OK && job && ocs_job_get_urgency<JUR_urg>(job) == 100.0 + JOB_ID &&
         job.get<JB_priority>() == 2048 && job.get<JB_ja_tasks>().size() == 2);
   CHECK(20, "the template holds the tickets the event carried, nothing else differs",
         ocs_ja_task_get_tickets<JTIX_tix>(job.get<JB_ja_template>().front()) == 900.0 &&
         ocs_test_bytes(job) == ocs_test_bytes(*expected));
}

/**
 * @brief An array task modify event as the event master builds it keeps the tickets the mirror holds [T21–T22]
 *
 * The event master leaves JAT_tickets out of sgeE_JATASK_MOD, because sgeE_JOB_TICKETS_MOD delivers them
 * (CS-913).
 *
 * @return nothing; CHECK records the results
 */
static void
test_jatask_mod_keeps_tickets() {
   ocs_test_setup_jobs();
   const auto payload = ocs_test_job(JOB_ID).get<JB_ja_tasks>().find_first<JAT_task_number>(2).clone();
   payload->set<JAT_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>());
   payload->set<JAT_status>(JTRANSFERING);
   const auto expected = ocs_test_job(JOB_ID).clone();
   expected->get<JB_ja_tasks>().find_first<JAT_task_number>(2).set<JAT_status>(JTRANSFERING);

   const auto event = ocs_test_event<ocs::tom::JAT>(sgeE_JATASK_MOD, JOB_ID, 2, *payload);
   const sge_callback_result result = ja_task_update_master_list(nullptr, SGE_TYPE_JATASK, SGE_EMA_MOD, *event,
                                                                 nullptr);
   const auto job = ocs_test_job(JOB_ID);
   const auto task = job.get<JB_ja_tasks>().find_first<JAT_task_number>(2);

   CHECK(21, "the task keeps its tickets, its status comes from the event",
         result == SGE_EMA_OK && task && ocs_ja_task_get_tickets<JTIX_tix>(task) == 22.0 &&
         task.get<JAT_status>() == JTRANSFERING);
   CHECK(22, "nothing else of the job or its tasks differs", ocs_test_bytes(job) == ocs_test_bytes(*expected));
}

/**
 * @brief sgeE_JOB_TICKETS_MOD carries the tickets of the granted queue instances and the mirror moves them into
 *        the queue instances [T23–T25]
 *
 * The payload is built as qmaster builds it (ocs_priority_tickets_payload()) and goes through a pack buffer. It is
 * the complete state: a queue instance without an entry has no tickets afterwards (CS-3330).
 *
 * @return nothing; CHECK records the results
 */
static void
test_tickets_event_queue_tickets() {
   ocs_test_setup_jobs();
   ocs_test_grant(ocs_test_task_2(), {{"all.q@host1", 1.0}, {"all.q@host2", 2.0}, {"all.q@host3", 0.0}});

   // the task as qmaster holds it: new task tickets, tickets in host1 and host3, none in host2
   const auto source = ocs_test_task_2().clone();
   source->set<JAT_tickets>(ocs_test_tickets(700.0));
   const auto source_granted = source->get<JAT_granted_destin_identifier_list>();
   source_granted.find_first<JG_qname>("all.q@host1").set<JG_tickets>(ocs_test_tickets(50.0));
   source_granted.find_first<JG_qname>("all.q@host2").set<JG_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>());
   source_granted.find_first<JG_qname>("all.q@host3").set<JG_tickets>(ocs_test_tickets(60.0));
   const auto expected = ocs_test_job(JOB_ID).clone();
   const auto expected_task = expected->get<JB_ja_tasks>().find_first<JAT_task_number>(2);
   static_cast<void>(expected->get<JB_ja_tasks>().extract(expected_task));
   // task 2 is the last task, so the expected job holds the tasks in the order of the master list
   expected->get<JB_ja_tasks>().push_back(source->clone());

   const auto payload = ocs_priority_tickets_payload(*source);
   const auto queues = payload->get<JTIX_queues>();
   CHECK(23, "the payload carries the task tickets and one named entry per queue instance with tickets",
         payload->get<JTIX_tix>() == 700.0 && queues && queues.size() == 2 &&
         queues.find_first<JTIX_qname>("all.q@host1").get<JTIX_tix>() == 50.0 &&
         queues.find_first<JTIX_qname>("all.q@host3").get<JTIX_tix>() == 60.0 &&
         !source->get<JAT_tickets>().get<JTIX_queues>());

   const auto event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 2, *payload);
   const sge_callback_result result = ocs_test_apply(event);
   const auto task = ocs_test_task_2();
   const auto granted = task.get<JAT_granted_destin_identifier_list>();
   CHECK(24, "the task holds the payload's state: task tickets, host1 and host3 tickets, none in host2",
         result == SGE_EMA_OK && ocs_ja_task_get_tickets<JTIX_tix>(task) == 700.0 &&
         ocs_granted_queue_get_tickets<JTIX_tix>(granted.find_first<JG_qname>("all.q@host1")) == 50.0 &&
         !granted.find_first<JG_qname>("all.q@host2").get<JG_tickets>() &&
         ocs_granted_queue_get_tickets<JTIX_sticket>(granted.find_first<JG_qname>("all.q@host3")) == 63.0 &&
         ocs_test_bytes(ocs_test_job(JOB_ID)) == ocs_test_bytes(*expected));

   // a payload without queue instance tickets: qmaster holds none, so the mirror holds none afterwards
   const auto plain = ocs_test_tickets(800.0);
   const auto plain_event = ocs_test_event<ocs::tom::JTIX>(sgeE_JOB_TICKETS_MOD, JOB_ID, 2, *plain);
   const sge_callback_result plain_result = ocs_test_apply(plain_event);
   bool none_left = true;
   for (const auto queue : ocs_test_task_2().get<JAT_granted_destin_identifier_list>()) {
      none_left = none_left && !queue.get<JG_tickets>();
   }
   CHECK(25, "a payload without JTIX_queues leaves no queue instance tickets",
         plain_result == SGE_EMA_OK && none_left && ocs_ja_task_get_tickets<JTIX_tix>(ocs_test_task_2()) == 800.0);
}

/**
 * @brief An array task modify event keeps the queue instance tickets the mirror holds [T26–T27]
 *
 * The event master leaves JG_tickets out of sgeE_JATASK_MOD; the mirror gives every granted queue instance of the
 * new task the tickets the queue instance of its name held, or none (CS-3330).
 *
 * @return nothing; CHECK records the results
 */
static void
test_jatask_mod_keeps_queue_tickets() {
   ocs_test_setup_jobs();
   ocs_test_grant(ocs_test_task_2(), {{"all.q@host1", 1.0}, {"all.q@host2", 2.0}});

   // the payload as the event master builds it: no task tickets, no queue instance tickets; host2 is gone,
   // host3 is new
   const auto payload = ocs_test_task_2().clone();
   payload->set<JAT_tickets>(ocs::tom::ElementPtr<ocs::tom::JTIX>());
   payload->set<JAT_status>(JTRANSFERING);
   payload->set<JAT_granted_destin_identifier_list>(ocs::tom::ListPtr<ocs::tom::JG>());
   ocs_test_grant(*payload, {{"all.q@host1", 0.0}, {"all.q@host3", 0.0}});

   const auto event = ocs_test_event<ocs::tom::JAT>(sgeE_JATASK_MOD, JOB_ID, 2, *payload);
   const sge_callback_result result = ja_task_update_master_list(nullptr, SGE_TYPE_JATASK, SGE_EMA_MOD, *event,
                                                                 nullptr);
   const auto task = ocs_test_task_2();
   const auto granted = task ? task.get<JAT_granted_destin_identifier_list>() : ocs::tom::List<ocs::tom::JG>();
   CHECK(26, "the queue instances come from the event, host1 keeps its tickets, the new host3 has none",
         result == SGE_EMA_OK && granted && granted.size() == 2 &&
         ocs_granted_queue_get_tickets<JTIX_tix>(granted.find_first<JG_qname>("all.q@host1")) == 1.0 &&
         !granted.find_first<JG_qname>("all.q@host3").get<JG_tickets>() &&
         !granted.find_first<JG_qname>("all.q@host2"));
   CHECK(27, "the task keeps its tickets, its status comes from the event",
         task && ocs_ja_task_get_tickets<JTIX_tix>(task) == 22.0 && task.get<JAT_status>() == JTRANSFERING);
}

/**
 * @brief The queue instance tickets of a payload reach their queue instances also in another order [T28]
 *
 * The payload normally lists the queue instances in the order of the granted queue list, which the receiver
 * walks in step; an entry out of that order is searched for (CS-3330).
 *
 * @return nothing; CHECK records the results
 */
static void
test_queue_tickets_other_order() {
   ocs_test_setup_jobs();
   ocs_test_grant(ocs_test_task_2(), {{"all.q@host1", 0.0}, {"all.q@host2", 0.0}, {"all.q@host3", 0.0}});

   auto payload = ocs_test_tickets(900.0);
   const auto queues = payload->get_or_create<JTIX_queues>();
   for (const auto &[name, base] : {std::pair<const char *, double>{"all.q@host3", 30.0},
                                    std::pair<const char *, double>{"all.q@host1", 10.0},
                                    std::pair<const char *, double>{"all.q@host2", 20.0}}) {
      auto entry = ocs_test_tickets(base);
      entry->set<JTIX_qname>(name);
      queues.push_back(std::move(entry));
   }
   ocs_priority_apply_tickets_payload(ocs_test_task_2(), std::move(payload));

   const auto granted = ocs_test_task_2().get<JAT_granted_destin_identifier_list>();
   const auto tix = [&granted](const char *name) {
      return ocs_granted_queue_get_tickets<JTIX_tix>(granted.find_first<JG_qname>(name));
   };
   CHECK(28, "every queue instance gets the entry of its name, whatever the order of the payload",
         tix("all.q@host1") == 10.0 && tix("all.q@host2") == 20.0 && tix("all.q@host3") == 30.0 &&
         ocs_ja_task_get_tickets<JTIX_tix>(ocs_test_task_2()) == 900.0 &&
         !ocs_test_task_2().get<JAT_tickets>().get<JTIX_queues>());
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   ocs::module_test::install_gcs_model();
   ocs::DataStore::select_active_ds(ocs::DataStore::Id::GLOBAL);

   const int ret = ocs::module_test::run(argc, argv, {
      {"PRIOEV-01", "the priority data events have texts (CS-913)",
       "event_text() renders sgeE_JOB_URGENCY_MOD and sgeE_JOB_TICKETS_MOD with their keys",
       {"build both events", "render them"},
       "the texts name the event type, the job and, for the task event, the task",
       {}, {1, 2}, test_event_text},
      {"PRIOEV-02", "the urgency event exchanges JB_urgency in place (CS-913)",
       "the job mirror applies sgeE_JOB_URGENCY_MOD to the job of the master list",
       {"fill the master job list", "send an urgency event through a pack buffer", "apply it"},
       "the job keeps its place and every other field, its urgency holds the new values",
       {}, {3, 4, 5}, test_urgency_event},
      {"PRIOEV-03", "the tickets event exchanges JAT_tickets of an enrolled task (CS-913)",
       "the job mirror applies sgeE_JOB_TICKETS_MOD to the enrolled task it addresses",
       {"fill the master job list", "send a tickets event for task 2", "apply it"},
       "task 2 holds the new values, the other task, the template and the job are unchanged",
       {}, {6, 7, 8}, test_tickets_event_enrolled},
      {"PRIOEV-04", "the tickets event for a task not enrolled goes to the template (CS-913)",
       "the job mirror applies sgeE_JOB_TICKETS_MOD for a task not enrolled, or task 0, to JB_ja_template",
       {"fill the master job list", "apply a tickets event for task 5", "apply a tickets event for task 0"},
       "the template holds the new values, the enrolled tasks and the job are unchanged",
       {}, {9, 10, 11}, test_tickets_event_template},
      {"PRIOEV-05", "an unknown job is no error (CS-913)",
       "the job mirror accepts both events for a job it does not hold, e.g. one a where clause left out",
       {"fill the master job list", "apply both events for job 999"},
       "both callbacks return SGE_EMA_OK, the master list is unchanged",
       {}, {12, 13}, test_unknown_job},
      {"PRIOEV-06", "an event without a sub-object removes it (CS-913)",
       "a missing sub-object reads as zeros, so an event without objects leaves the target without one",
       {"fill the master job list", "apply both events without objects"},
       "the job has no urgency, task 1 no tickets, everything else is unchanged",
       {}, {14}, test_event_without_payload},
      {"PRIOEV-07", "targets a reduced layout leaves out drop the events (CS-913)",
       "a client with a what clause holds jobs without JB_urgency, JB_ja_template, JB_ja_tasks or a template "
       "without JAT_tickets; the job mirror drops the events then, the template is never written for a task that "
       "may be enrolled",
       {"fill the master job list with a reduced job, once per layout", "apply the event the layout leaves out"},
       "every callback returns SGE_EMA_OK, every job is byte-identical to its state before",
       {}, {15, 16, 17, 18}, test_reduced_layouts},
      {"PRIOEV-08", "a job modify event keeps the urgency of the mirror (CS-913)",
       "the event master leaves JB_urgency out of sgeE_JOB_MOD and keeps the template tickets; the job mirror "
       "keeps the urgency it holds and takes the template from the event",
       {"fill the master job list", "apply a job modify event without urgency and with new template tickets"},
       "the job keeps its urgency and its tasks, priority and template tickets come from the event",
       {}, {19, 20}, test_job_mod_keeps_urgency},
      {"PRIOEV-09", "an array task modify event keeps the tickets of the mirror (CS-913)",
       "the event master leaves JAT_tickets out of sgeE_JATASK_MOD; the array task mirror keeps the tickets it "
       "holds",
       {"fill the master job list", "apply a task modify event without tickets and with a new status"},
       "the task keeps its tickets, its status comes from the event",
       {}, {21, 22}, test_jatask_mod_keeps_tickets},
      {"PRIOEV-10", "the tickets event carries the queue instance tickets (CS-3330)",
       "qmaster puts the tickets of the granted queue instances into JTIX_queues of the tickets event; the job "
       "mirror moves them into JG_tickets, the payload is the complete state",
       {"fill the master job list, task 2 in three queue instances", "build the payload as qmaster does",
        "apply it", "apply a payload without queue instance tickets"},
       "the queue instances hold the payload's tickets, none where the payload has no entry",
       {}, {23, 24, 25}, test_tickets_event_queue_tickets},
      {"PRIOEV-11", "an array task modify event keeps the queue instance tickets (CS-3330)",
       "the event master leaves JG_tickets out of sgeE_JATASK_MOD; the array task mirror keeps them per queue "
       "instance name",
       {"fill the master job list, task 2 in two queue instances with tickets",
        "apply a task modify event with one old and one new queue instance"},
       "the old queue instance keeps its tickets, the new one has none",
       {}, {26, 27}, test_jatask_mod_keeps_queue_tickets},
      {"PRIOEV-12", "queue instance tickets in another order reach their queue instances (CS-3330)",
       "the receiver walks the payload in the order of the granted queue list and searches an entry out of order",
       {"fill the master job list, task 2 in three queue instances", "apply a payload with the entries reversed"},
       "every queue instance holds the tickets of its entry",
       {}, {28}, test_queue_tickets_other_order},
   });

   ocs::DataStore::free_master_list(SGE_TYPE_JOB);
   return ret;
}
