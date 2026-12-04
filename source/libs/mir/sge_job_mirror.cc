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
 * @brief Mirroring the job list
 *
 * Also carries the scheduler job info - the reason messages for pending jobs -
 * which is a list of its own.
 *
 * @see sge_job_mirror.h
 * @see sge_mirror.h
 */

#include <utility>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_job.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_PriorityTake.h"
#include "sgeobj/tom/ocs_tom_CT.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "mir/msg_mirlib.h"
#include "mir/sge_mirror.h"
#include "mir/sge_job_mirror.h"
#include "mir/sge_ja_task_mirror.h"
#include "mir/sge_pe_task_mirror.h"

static bool job_update_master_list_usage(ocs::tom::List<ocs::tom::JB> job_list, ocs::tom::Element<ocs::tom::ET> event);

/**
 * @brief Take the sub-object out of the event of a priority data event (sgeE_JOB_URGENCY_MOD,
 *        sgeE_JOB_TICKETS_MOD)
 *
 * The event carries a list with one element, the new sub-object. It is taken out of the event's list, which
 * stays in the event and is freed with it. An event without objects gives no sub-object: the values read 0
 * then (CS-913).
 *
 * @tparam T the object type of the sub-object, JUR or JTIX
 * @param event the event (ET)
 * @return the sub-object, free and owned by the caller; empty if the event carried none
 */
template <ocs::tom::ObjectType T>
static ocs::tom::ElementPtr<T>
ocs_job_mirror_take_event_object(const ocs::tom::Element<ocs::tom::ET> event) {
   const auto objects = ocs_mirror_event_objects<T>(event);
   if (!objects || objects.empty()) {
      return {};
   }
   return objects.extract(objects.front());
}

/**
 * @brief Apply an sgeE_JOB_URGENCY_MOD event: exchange the urgency sub-object (JB_urgency) of a job in place
 *
 * The job stays where it is in the master list, only its sub-object is replaced. Nothing else of the job
 * changes. A job the mirror does not hold, e.g. one a where clause of the client left out, and a job reduced to
 * fields without JB_urgency are no error: the event is dropped (CS-913).
 *
 * @param job the job the event is addressed to, from the master list; may be empty
 * @param event the event (ET); its sub-object (JUR) is taken over into the job
 * @return always SGE_EMA_OK
 */
static sge_callback_result
ocs_job_mirror_update_urgency(const ocs::tom::Element<ocs::tom::JB> job, const ocs::tom::Element<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);

   if (!job || !job.has<JB_urgency>()) {
      DPRINTF("dropping urgency event for job " sge_u32 " the mirror does not hold\n", event.get<ET_intkey>());
      DRETURN(SGE_EMA_OK);
   }

   // the old sub-object is freed with the replacement
   job.set<JB_urgency>(ocs_job_mirror_take_event_object<ocs::tom::JUR>(event));

   DRETURN(SGE_EMA_OK);
}

/**
 * @brief Apply an sgeE_JOB_TICKETS_MOD event: exchange the tickets sub-object (JAT_tickets) of an array task
 *        or of the job's template in place
 *
 * The event carries the real task number, also when qmaster stored the values in the template of a pending
 * job. The same rule as for the ticket orders in qmaster applies: if the job holds the task enrolled, the task
 * gets the sub-object, otherwise the template (JB_ja_template); a task number 0 always addresses the template.
 * Nothing else of the job or the task changes. A job, task or template the mirror does not hold, or one reduced
 * to fields without JAT_tickets, is no error: the event is dropped (CS-913). The tickets of the granted queue
 * instances the event carries (JTIX_queues) go into the granted queue instances of the task (JG_tickets), see
 * ocs_priority_apply_tickets_payload() (CS-3330). A job reduced to fields without
 * JB_ja_tasks drops every event for a task number other than 0, because the task may be enrolled: the template
 * is not touched then.
 *
 * @param job the job the event is addressed to, from the master list; may be empty
 * @param event the event (ET); its sub-object (JTIX) is taken over into the task or the template, its queue
 *        instance tickets into the granted queue instances
 * @return always SGE_EMA_OK
 */
static sge_callback_result
ocs_job_mirror_update_tickets(const ocs::tom::Element<ocs::tom::JB> job, const ocs::tom::Element<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);

   const uint32_t ja_task_id = event.get<ET_intkey2>();
   ocs::tom::Element<ocs::tom::JAT> target;
   // without JB_ja_tasks the mirror cannot tell an enrolled task from one that is not: the template is not
   // touched then, an enrolled task must never overwrite it
   if (job && (ja_task_id == 0 || job.has<JB_ja_tasks>())) {
      if (ja_task_id != 0) {
         target = job_search_task(job, nullptr, ja_task_id);
      }
      if (!target && job.has<JB_ja_template>()) {
         if (const auto templates = job.get<JB_ja_template>(); templates && !templates.empty()) {
            target = templates.front();
         }
      }
   }

   if (!target || !target.has<JAT_tickets>()) {
      DPRINTF("dropping tickets event for task " sge_u32 "." sge_u32 " the mirror does not hold\n",
              event.get<ET_intkey>(), ja_task_id);
      DRETURN(SGE_EMA_OK);
   }

   // the old sub-objects are freed with the replacement
   ocs_priority_apply_tickets_payload(target, ocs_job_mirror_take_event_object<ocs::tom::JTIX>(event));

   DRETURN(SGE_EMA_OK);
}

/**
 * @brief Update usage for a jobs tasks
 *
 * Events containing usage reports are sent for a jobs tasks.
 * This can be array tasks (where a non array job has a single
 * array task) or tasks of a parallel job.
 * This function decides which type of task has to receive
 * the updated usage report and passes the event
 * information to the corresponding update functions.
 *
 * @param job_list master job list (JB)
 * @param event the event (ET) containing the new usage list, which is taken over
 *
 * @return true, if the operation succeeds, else false
 *
 * @see `pe_task_update_master_list_usage()`
 */
static bool job_update_master_list_usage(const ocs::tom::List<ocs::tom::JB> job_list,
                                         const ocs::tom::Element<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);

   bool ret = true;
   uint32_t job_id, ja_task_id;
   const char *pe_task_id;

   job_id = event.get<ET_intkey>();
   ja_task_id = event.get<ET_intkey2>();
   pe_task_id = event.get<ET_strkey>();

   if(ja_task_id == 0) {
      dstring id_dstring = DSTRING_INIT;
      ERROR(MSG_JOB_RECEIVEDINVALIDUSAGEEVENTFORJOB_S, job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      sge_dstring_free(&id_dstring);
      ret = false;
   }

   if (pe_task_id != nullptr) {
      /* usage for a pe task */
      ret = pe_task_update_master_list_usage(job_list, event) != SGE_EMA_FAILURE;
   } else {
      /* usage for a ja task */
      ret = ja_task_update_master_list_usage(job_list, event) != SGE_EMA_FAILURE;
   }

   DRETURN(ret);
}

/**
 * @brief Update the master list of jobs
 *
 * Update the global master list of jobs
 * based on an event.
 * The function is called from the event mirroring interface.
 * A jobs array tasks are not updated by this function,
 * as they are maintained by separate events.
 * In addition, some scheduler specific attributes, that
 * are only used in scheduler, are not updated.
 * The priority data events (sgeE_JOB_URGENCY_MOD, sgeE_JOB_TICKETS_MOD) only exchange the urgency of the job
 * or the tickets of one of its tasks or its template, see ocs_job_mirror_update_urgency() and
 * ocs_job_mirror_update_tickets(). A modify event of the job keeps the urgency the mirror holds (JB_urgency),
 * as it keeps the array tasks; the template the event carries brings its tickets along (CS-913).
 *
 * @param evc the event client the event arrived on
 * @param type event type
 * @param action action to perform
 * @param event the event (ET); its job is taken over into the master list
 * @param clientdata client data
 *
 * @return SGE_EMA_OK if the update is successful, else SGE_EMA_FAILURE
 *
 * @note The function should only be called from the event mirror interface.
 *
 * @see `sge_mirror_update_master_list()`, `job_update_master_list_usage`
 */
sge_callback_result
job_update_master_list([[maybe_unused]] sge_evc_class_t *evc, [[maybe_unused]] const sge_object_type type,
                       const sge_event_action action, const ocs::tom::Element<ocs::tom::ET> event,
                       [[maybe_unused]] void *clientdata) {
   DENTER(TOP_LAYER);
   // the array tasks of the job, kept across a modify event
   ocs::tom::ListPtr<ocs::tom::JAT> ja_tasks;
   // the urgency of the job, kept across a modify event: only sgeE_JOB_URGENCY_MOD changes it (CS-913)
   ocs::tom::ElementPtr<ocs::tom::JUR> urgency;
   bool keep_urgency = false;
   char id_buffer[MAX_STRING_SIZE];
   dstring id_dstring;

   sge_dstring_init(&id_dstring, id_buffer, MAX_STRING_SIZE);

   const uint32_t job_id = event.get<ET_intkey>();
   const auto job = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().find_first<JB_job_number>(job_id);

   if (action == SGE_EMA_MOD) {
      uint32_t event_type = event.get<ET_type>();

      // the priority data events change one sub-object in place; an unknown job is no error for them
      if (event_type == sgeE_JOB_URGENCY_MOD) {
         DRETURN(ocs_job_mirror_update_urgency(job, event));
      }
      if (event_type == sgeE_JOB_TICKETS_MOD) {
         DRETURN(ocs_job_mirror_update_tickets(job, event));
      }

      if (!job) {
         ERROR(MSG_JOB_CANTFINDJOBFORUPDATEIN_SS, job_get_id_string(job_id, 0, nullptr, &id_dstring),
               "job_update_master_list");
         DRETURN(SGE_EMA_FAILURE);
      }

      if (event_type == sgeE_JOB_USAGE || event_type == sgeE_JOB_FINAL_USAGE ) {
         /* special handling needed for JOB_USAGE and JOB_FINAL_USAGE events.
         * they are sent for jobs, ja_tasks and pe_tasks and only contain
         * the usage list.
         * Preferable would probably be to send MOD events for the different
         * object types.
         */
         const bool ret = job_update_master_list_usage(ocs::DataStore::master_list_rw<SGE_TYPE_JOB>(), event);
         DRETURN(ret?SGE_EMA_OK:SGE_EMA_FAILURE);
      } else if (event_type == sgeE_JOB_FINISH) {
         // @todo instead of data of a job a job report is received. why?
         DRETURN(SGE_EMA_OK);
      } else {
         /* this is the true modify event.
          * we may not update several fields:
          * - JB_ja_tasks is the task list - it is maintained by JATASK events
          * - JB_host and JB_category are scheduler internal attributes
          *   they may not be overwritten.
          *   Better would be to move them from JB to some scheduler specific
          *   object.
          */

          // a job event carries jobs (JB)
          const auto event_job = ocs_mirror_event_objects<ocs::tom::JB>(event).front();
          if (event_job) {
             // Preserve old ja_tasks list. Job update events will not contain them
             ja_tasks = job.exchange<JB_ja_tasks>(std::move(ja_tasks));

             // Preserve the urgency; job update events do not contain it either (CS-913)
             if (job.has<JB_urgency>() && event_job.has<JB_urgency>()) {
                urgency = job.take<JB_urgency>();
                keep_urgency = true;
             }

             // @todo Why is that needed?
             const bool has_host = event_job.has<JB_host>();
             if (has_host) {
                event_job.set<JB_host>(job.get<JB_host>());
             }

             // find category ID
             uint32_t category_id = 0;
             const bool has_category_id = event_job.has<JB_category_id>();
             if (has_category_id) {
                category_id = event_job.get<JB_category_id>();
             }

             // convert category id to category ref for the modified job within the current client
             // (scheduler, reader, ...)
             const bool has_category = event_job.has<JB_category>();
             if (has_category && has_category_id) {
                // the master category list (CT), read access as master_list() gives it; JB_category is a
                // reference field, which takes the raw element
                ocs::tom::ElementData *category =
                   ocs::DataStore::master_list_rw<SGE_TYPE_CATEGORY>(true).find_first<CT_id>(category_id);

                event_job.set<JB_category>(category);
             }
          }
      }
   }

   if (ocs_mirror_update_data_store_list<SGE_TYPE_JOB>(job, job_get_id_string(job_id, 0, nullptr, &id_dstring),
                                                       action, event) != SGE_EM_OK) {
      DRETURN(SGE_EMA_FAILURE);
   }

   /* restore ja_task list after modify event */
   if (action == SGE_EMA_MOD && ja_tasks) {
      /* we have to search the replaced job */
      const auto new_job = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().find_first<JB_job_number>(job_id);
      if (!new_job) {
         ERROR(MSG_JOB_CANTFINDJOBFORUPDATEIN_SS, job_get_id_string(job_id, 0, nullptr, &id_dstring),
               "job_update_master_list");
         DRETURN(SGE_EMA_FAILURE);
      }

      // the list the event brought in comes back and is freed with the handle
      ja_tasks = new_job.exchange<JB_ja_tasks>(std::move(ja_tasks));
      ja_tasks.reset();
   }

   /* restore the urgency after modify event (CS-913) */
   if (keep_urgency) {
      const auto new_job = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().find_first<JB_job_number>(job_id);
      if (!new_job) {
         ERROR(MSG_JOB_CANTFINDJOBFORUPDATEIN_SS, job_get_id_string(job_id, 0, nullptr, &id_dstring),
               "job_update_master_list");
         DRETURN(SGE_EMA_FAILURE);
      }
      // what the event brought in is freed with the replacement
      new_job.set<JB_urgency>(std::move(urgency));
   }

   DRETURN(SGE_EMA_OK);
}

/**
 * @brief Update the master list of scheduler job info
 *
 * The reason messages the scheduler produced for pending jobs.
 *
 * @param evc the event client the event arrived on
 * @param type event type; always SGE_TYPE_JOB_SCHEDD_INFO, the mirror table calls this function for it only
 * @param action action to perform
 * @param event the event (ET); its scheduler job info is taken over into the master list
 * @param clientdata client data
 *
 * @return always SGE_EMA_OK
 *
 * @note The function should only be called from the event mirror interface.
 */
sge_callback_result
job_schedd_info_update_master_list([[maybe_unused]] sge_evc_class_t *evc,
                                   [[maybe_unused]] const sge_object_type type,
                                   [[maybe_unused]] const sge_event_action action,
                                   const ocs::tom::Element<ocs::tom::ET> event, [[maybe_unused]] void *clientdata) {
   DENTER(TOP_LAYER);

   // the event carries the whole list (one element) and the master list takes the event's list over; an event
   // without schedd info leaves no list
   auto info_list = ocs_mirror_exchange_event_objects<ocs::tom::SME>(event, ocs::tom::ListPtr<ocs::tom::SME>());
   if (info_list && info_list->empty()) {
      info_list.reset();
   }

   // the data store slot (never nullptr) gets the new list; the old one is freed
   ocs::DataStore::replace_master_list<SGE_TYPE_JOB_SCHEDD_INFO>(std::move(info_list));

   DRETURN(SGE_EMA_OK);
}
