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
#include <cstring>
#include <string>

#include "uti/sge_bitfield.h"
#include "uti/sge_component.h"
#include "uti/sge_dstring.h"
#include "uti/sge_hostname.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_cqueue.h"

#include "sge.h"
#include "basis_types.h"
#include "job_exit.h"
#include "execution_states.h"
#include "mail.h"
#include "symbols.h"
#include "reschedule.h"
#include "configuration_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "sge_give_jobs.h"
#include "msg_qmaster.h"

u_long64 add_time = 0;

static u_long32
reschedule_unknown_timeout(lListElem *hep);

static void
update_reschedule_unknown_timeout(lListElem *host);

static lListElem *
get_from_reschedule_unknown_list(const lListElem *host, u_long32 job_number, u_long32 task_number);

static bool
is_master_host_entry(const lListElem *ruep);

static bool
has_master_host_entry(const lList *rulp, u_long32 job_number, u_long32 task_number);

static void
clear_deferred_start_of_task(u_long32 job_number, u_long32 task_number, u_long64 gdi_session);

/****** qmaster/reschedule/reschedule_unknown_event() *************************
*  NAME
*     reschedule_unknown_event() -- event handler to reschedule jobs
*
*  SYNOPSIS
*     void reschedule_unknown_event(te_event_t anEvent)
*
*  FUNCTION
*     This function initiates the automatic rescheduling for certain
*     jobs running on a specific host. These jobs will be put back into
*     the list of pending jobs.
*     The function is triggered by TYPE_RESCHEDULE_UNKNOWN_EVENT's.
*     TYPE_RESCHEDULE_UNKNOWN_EVENT's occure when the configured
*     "reschedule_unknown" timout value rundown. The clock tiggering
*     this event handler will be wind up with a call of
*     reschedule_unknown_trigger() in following situations:
*
*        - a execution host went in unknown state due to missing
*          load reports
*           * execd was shut down (qconf -ke)
*           * execd died (kill or coredump)
*           * network or host problems (machine crashed, cable problem ...)
*        - qmaster startup (all execution hosts are in unknown state)
*
*  INPUTS
*     sge_timed_event_t* - timed event
*
*  RESULT
*     void - none
*
*  NOTES
*     MT-NOTE: reschedule_unknown_event() is NOT MT safe
*
*******************************************************************************/
void reschedule_unknown_event(te_event_t anEvent, monitoring_t *monitor) {
   const lListElem *qep;            /* QU_Type */
   lList *answer_list = nullptr; /* AN_Type */
   lListElem *hep;            /* EH_Type */
   const lList *master_list = *ocs::DataStore::get_master_list(SGE_TYPE_CQUEUE);
   u_long64 timeout = sge_gmt32_to_gmt64(te_get_first_numeric_key(anEvent));
   u_long64 new_timeout;
   char *hostname = te_get_alphanumeric_key(anEvent);

   DENTER(TOP_LAYER);

   MONITOR_WAIT_TIME(SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE), monitor);

   /*
    * is the automatic rescheduling disabled
    */
   if (mconf_get_disable_reschedule()) {
      DTRACE;
      goto Error;
   }

   /*
    * locate the host object which went in unknown-state
    */
   if (!(hep = host_list_locate(*ocs::DataStore::get_master_list(SGE_TYPE_EXECHOST), hostname))) {
      DTRACE;
      goto Error;
   }

   /*
    * Did someone change the timeout value?
    */
   new_timeout = sge_gmt32_to_gmt64(reschedule_unknown_timeout(hep));
   if (new_timeout == 0) {
      INFO(MSG_RU_CANCELED_S, hostname);
      DTRACE;
      goto Error;
   } else if (new_timeout + add_time > timeout) {
      te_event_t ev = nullptr;
      u_long64 delta = new_timeout + add_time;
      u_long64 when = sge_get_gmt64() + delta - timeout;
      ev = te_new_event(when, TYPE_RESCHEDULE_UNKNOWN_EVENT, ONE_TIME_EVENT, delta, 0, hostname);
      te_add_event(ev);
      te_free_event(&ev);
      DTRACE;
      goto Error;
   }

   /*
    * Check if host is still in unknown state
    */
   for_each_ep(qep, master_list) {
      const lListElem *qinstance = lGetElemHost(lGetList(qep, CQ_qinstances), QU_qhostname, hostname);

      if (qinstance != nullptr) {
         if (!qinstance_state_is_unknown(qinstance)) {
            DTRACE;
            goto Error;
         }
      }
   }

   /*
    * Find all jobs currently running on the host which went into
    * unknown state and append the jobids/taskids into
    * a sublist of the exechost object
    */
   reschedule_jobs(hep, 0, &answer_list, monitor, false, nullptr, nullptr, ocs::SessionManager::GDI_SESSION_NONE);
   lFreeList(&answer_list);

   Error:
   sge_free(&hostname);

   SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);
   DRETURN_VOID;
}

/**
 * @brief Reschedule the jobs running on a host or in a queue instance
 *
 * Not all jobs are rescheduled, reschedule_job() describes which ones are.
 *
 * An orphaned queue instance is deleted with the exit of its last task (job_exit.cc), so a queue instance may be
 * gone after a job was rescheduled. Only its name is kept, and the instance is looked up again before each job.
 * When it is gone, no task runs in it any more (CS-3441).
 *
 * @param ep host or queue instance (EH_Type or QU_Type); a queue instance is not read after the first job
 * @param force force the rescheduling of certain jobs (boolean)
 * @param answer answer list (AN_Type)
 * @param monitor monitoring structure
 * @param is_manual indicator for manual (e.g. 'qmod -rj') or automatic (e.g. execd goes down) rescheduling
 * @param caller_user user who triggered a manual rescheduling, nullptr for an automatic one
 * @param caller_host host from which a manual rescheduling was triggered, nullptr for an automatic one
 * @param gdi_session the GDI session
 *
 * @return 0 on success; 1 if one of the parameters was invalid
 */
int
reschedule_jobs(lListElem *ep, u_long32 force, lList **answer, monitoring_t *monitor,
                bool is_manual, const char *caller_user, const char *caller_host, u_long64 gdi_session) {
   int ret = 1;

   DENTER(TOP_LAYER);

   /*
    * if ep is of type EH_Type than we will reschedule all jobs
    * running on that host. if it is of type QU_Type than we will
    * only reschedule the jobs for that queue
    */
   const bool is_queue = object_has_type(ep, QU_Type);
   if (object_has_type(ep, EH_Type) || is_queue) {
      std::string queue_name;
      if (is_queue) {
         queue_name = lGetString(ep, QU_full_name);
      }

      /*
       * Find all jobs currently running on the host/queue
       * append the jobids/taskids into a sublist of the exechost object
       */
      lListElem *next_jep = lFirstRW(*ocs::DataStore::get_master_list_rw(SGE_TYPE_JOB));
      while (next_jep != nullptr) {
         lListElem *jep = next_jep;
         next_jep = lNextRW(jep);

         lListElem *this_ep = ep;
         if (is_queue) {
            this_ep = cqueue_list_locate_qinstance(*ocs::DataStore::get_master_list_rw(SGE_TYPE_CQUEUE),
                                                   queue_name.c_str());
            if (this_ep == nullptr) {
               DPRINTF("queue instance %s is gone, no more jobs to reschedule in it\n", queue_name.c_str());
               break;
            }
         }
         reschedule_job(jep, nullptr, this_ep, force, answer, monitor, is_manual, caller_user, caller_host,
                        gdi_session);
      }
      ret = 0;
   }

   DRETURN(ret);
}

/**
 * @brief Reschedule array tasks or jobs
 *
 * This function is able to reschedule:
 *   (a) a job with all its array tasks running anywhere (jatep == nullptr && ep == nullptr)
 *   (b) one array task running anywhere (jatep != nullptr && ep == nullptr)
 *   (c) all tasks of a job running on a certain host/queue (jatep == nullptr && ep != nullptr)
 *   (d) one array task running on a certain host/queue (jatep != nullptr && ep != nullptr)
 *
 * Additionally to the conditions above jobs/tasks will only be rescheduled if they fulfill the following
 * requirements:
 *   (1) not pending
 *   (2) restartable ("rerun" of the queue is "true" or "qsub -r y")
 *   (3) not interactive (qsh, qlogin, qrsh)
 *   (4) ckpt job and "when" of ckpt-obj contains "r" flag
 *   (5) was not deleted previously (qdel)
 * It is possible to force the rescheduling of jobs/tasks not fulfilling condition (2), (4) and (5) if the force
 * parameter is 1.
 *
 * Of a queue instance only the names are kept: an orphaned queue instance is deleted with the exit of its last
 * task (job_exit.cc), which sge_job_exit() below can be. @p ep is therefore not read after the first task was
 * rescheduled (CS-3441).
 *
 * @param jep job (JB_Type)
 * @param jatep array task (JAT_Type or nullptr)
 * @param ep host or queue instance (EH_Type or QU_Type or nullptr)
 * @param force force rescheduling (boolean)
 * @param answer answer list (AN_Type)
 * @param monitor monitoring structure
 * @param is_manual indicator for manual (e.g. 'qmod -rj') or automatic (e.g. execd goes down) rescheduling
 * @param caller_user user who triggered a manual rescheduling, nullptr for an automatic one
 * @param caller_host host from which a manual rescheduling was triggered, nullptr for an automatic one
 * @param gdi_session the GDI session
 *
 * @return 0 on success
 */
int reschedule_job(lListElem *jep, lListElem *jatep, lListElem *ep,
                   u_long32 force, lList **answer, monitoring_t *monitor, bool is_manual,
                   const char *caller_user, const char *caller_host, u_long64 gdi_session) {
   lListElem *hep = nullptr;     /* EH_Type */
   lListElem *this_jatep;        /* JAT_Type */
   lListElem *next_jatep;        /* JAT_Type */
   char mail_ids[256];
   char mail_type[256];
   u_long32 job_number;
   u_long32 job_now;
   const char *hostname;
   int ret = 0;

   DENTER(TOP_LAYER);

   job_number = lGetUlong(jep, JB_job_number);

   /*
    * if ep is of type EH_Type than we will reschedule all tasks
    * running on that host. if it is of type QU_Type than we will
    * only reschedule the tasks for that queue. if it is nullptr than we will
    * reschedule all tasks of that job
    *
    * Of a queue instance only the names are kept, sge_job_exit() below may delete an orphaned queue
    * instance (CS-3441).
    */
   std::string queue_name;
   std::string queue_host_name;
   const bool by_queue = ep != nullptr && object_has_type(ep, QU_Type);
   if (ep != nullptr && object_has_type(ep, EH_Type)) {
      hep = ep;
   } else if (by_queue) {
      queue_name = lGetString(ep, QU_full_name);
      queue_host_name = lGetHost(ep, QU_qhostname);
      hep = host_list_locate(*ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST), queue_host_name.c_str());
   }

   /*
    * if jatep is nullptr then reschedule all tasks of this job
    */
   if (jatep) {
      next_jatep = jatep;
   } else {
      next_jatep = lFirstRW(lGetList(jep, JB_ja_tasks));
   }

   while ((this_jatep = next_jatep)) {
      const lListElem *first_granted_queue;  /* JG_Type */
      lListElem *host;                 /* EH_Type */
      const lList *granted_qs;
      u_long32 task_number;
      u_long32 found;

      if (jatep) {
         next_jatep = nullptr;
      } else {
         next_jatep = lNextRW(this_jatep);
      }

      granted_qs = lGetList(this_jatep, JAT_granted_destin_identifier_list);
      first_granted_queue = lFirst(granted_qs);

      /*
       * Jobs which have no granted queue can not be rescheduled (skip pending jobs)
       */
      if (first_granted_queue == nullptr) {
         continue;
      }

      task_number = lGetUlong(this_jatep, JAT_task_number);

      if (job_is_array(jep)) {
         snprintf(mail_ids, sizeof(mail_ids), sge_u32"." sge_u32, job_number, task_number);
         sge_strlcpy(mail_type, MSG_RU_TYPEJOBARRAY, sizeof(mail_type));
      } else {
         snprintf(mail_ids, sizeof(mail_ids), sge_u32, job_number);
         sge_strlcpy(mail_type, MSG_RU_TYPEJOB, sizeof(mail_type));
      }

      if (by_queue) {
         hostname = queue_host_name.c_str();
      } else if (hep != nullptr) {
         hostname = lGetHost(hep, EH_name);
      } else {
         hostname = nullptr;
      }

      /*
       * We will skip current job if it is a
       *    - non-PE job and it is not running in queue/host
       *    - PE job where the master task is not running in queue/host (RESCHEDULE_SLAVE is false)
       *    - PE job where none of the tasks is running in queue/host (RESCHEDULE_SLAVE is true)
       */
      {
         const char *the_queuename = by_queue ? queue_name.c_str() : nullptr;
         const char *the_hostname = hep != nullptr ? lGetHost(hep, EH_name) : nullptr;

         /*
          * If RESCHEDULE_SLAVE is set then
          *    we have to check each granted queue because PE jobs should be
          *    rescheduled also if only one PE slave task is running in that queue/host
          * otherwise
          *    PE jobs will only be rescheduled when the master task is effected
          */
         if (mconf_get_enable_reschedule_slave()) {
            const lListElem *granted_q;
            bool one_matched = false;

            for_each_ep(granted_q, granted_qs) {
               if ((the_queuename != nullptr && strcmp(lGetString(granted_q, JG_qname), the_queuename) == 0) ||
                   (the_hostname != nullptr && sge_hostcmp(lGetHost(granted_q, JG_qhostname), the_hostname) == 0)) {
                  one_matched = true;
                  break;
               }
            }
            if (!one_matched) {
               continue;
            }
         } else {
            if ((the_queuename != nullptr && strcmp(lGetString(first_granted_queue, JG_qname), the_queuename)) ||
                (the_hostname != nullptr && sge_hostcmp(lGetHost(first_granted_queue, JG_qhostname), the_hostname))) {
               continue;
            }
         }
      }

      /*
       * Is this job tagged as restartable?
       * If the forced flag is set we will also reschedule this job!
       */
      if (!force && lGetUlong(jep, JB_restart) == 2) {
         if (mconf_get_enable_reschedule_kill()) {
            INFO(MSG_RU_REAPING_NOT_RESTARTABLE_SS, mail_type, mail_ids);
            sge_commit_job(jep, this_jatep, nullptr, COMMIT_ST_FINISHED_FAILED_EE,
                           COMMIT_DEFAULT | COMMIT_NEVER_RAN, monitor, gdi_session);
            continue;
         } else {
            INFO(MSG_RU_NOT_RESTARTABLE_SS, mail_type, mail_ids);
            answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
         }
         continue;
      }

      /*
       * qsh, qlogin, qrsh, qrlogin-jobs won't be rescheduled automatically
       * (immediate jobs (qsub -now y ...) will be rescheduled)
       */
      job_now = lGetUlong(jep, JB_type);
      if (JOB_TYPE_IS_QSH(job_now) || JOB_TYPE_IS_QLOGIN(job_now)
          || JOB_TYPE_IS_QRSH(job_now) || JOB_TYPE_IS_QRLOGIN(job_now)) {
         INFO(MSG_RU_INTERACTIVEJOB_SSS, mail_ids, mail_type, mail_type);
         answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
         continue;
      }

      /*
       * ckpt-jobs will only be rescheduled when the "when" attribute
       * contains an appropriate flag or when the forced flag is set
       */
      if (!force && lGetString(jep, JB_checkpoint_name)) {
         const lListElem *ckpt_ep = ckpt_list_locate(*ocs::DataStore::get_master_list(SGE_TYPE_CKPT),
                                                     lGetString(jep, JB_checkpoint_name));
         if (ckpt_ep) {
            u_long32 flags;

            flags = lGetUlong(jep, JB_checkpoint_attr);
            if (!flags) {
               flags = sge_parse_checkpoint_attr(lGetString(ckpt_ep, CK_when));
            }
            if (!(flags & CHECKPOINT_AT_AUTO_RES)) {
               INFO(MSG_RU_CKPTNOTVALID_SSS, mail_ids, lGetString(ckpt_ep, CK_name), mail_type);
               answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
               continue;
            }
         } else {
            INFO(MSG_RU_CKPTEXIST_SS, mail_ids, lGetString(ckpt_ep, CK_name));
            answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
            continue;
         }
      }

      /*
       * Jobs which were registered for deletion will
       * not be automatically rescheduled (exception: forced flag)
       */
      if (!force && (lGetUlong(this_jatep, JAT_state) & JDELETED)) {
         INFO(MSG_RU_INDELETEDSTATE_SS, mail_type, mail_ids);
         answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
         continue;
      }

      /*
       * If the user did not use the -r flag during submit
       * we have to check the queue default (exception: forced flag)
       */
      if (!force && lGetUlong(jep, JB_restart) == 0) {
         const lListElem *queue = cqueue_list_locate_qinstance(*ocs::DataStore::get_master_list(SGE_TYPE_CQUEUE),
                                                               lGetString(first_granted_queue, JG_qname));
         if (queue == nullptr || !lGetBool(queue, QU_rerun)) {
            if (mconf_get_enable_reschedule_kill()) {
               INFO(MSG_RU_REAPING_NOT_RESTARTABLE_SS, mail_type, mail_ids);
               sge_commit_job(jep, this_jatep, nullptr, COMMIT_ST_FINISHED_FAILED_EE,
                              COMMIT_DEFAULT | COMMIT_NEVER_RAN, monitor, gdi_session);
               continue;

            } else {
               INFO(MSG_RU_NORERUNQUEUE_SSS, mail_type, mail_ids,
                    queue != nullptr ? lGetString(queue, QU_full_name) : "none");
               answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
               continue;
            }
         }
      }

      /*
       * Is this task already contained in the list?
       * Append it if necessary
       */
      if (hep && !sge_hostcmp(lGetHost(first_granted_queue, JG_qhostname), lGetHost(hep, EH_name))) {
         host = hep;
      } else {
         host = host_list_locate(*ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST),
                                 lGetHost(first_granted_queue, JG_qhostname));
         hostname = lGetHost(first_granted_queue, JG_qhostname);
      }
      if (get_from_reschedule_unknown_list(host, job_number, task_number)) {
         found = 1;
      } else {
         found = 0;
      }

      if (!found) {
         add_to_reschedule_unknown_list(host, job_number, task_number, 0, gdi_session);
         ret = 0;
      }

      /*
       * Mails and messages
       */
      if (!found) {
         u_long32 mail_options;
         char mail_action[256];

         mail_options = lGetUlong(jep, JB_mail_options);
         if (force) {
            sge_strlcpy(mail_action, MSG_RU_FORCEDR, sizeof(mail_action));
         } else {
            sge_strlcpy(mail_action, MSG_RU_PUSHEDR, sizeof(mail_action));
         }
         if (VALID(MAIL_AT_ABORT, mail_options)) {
            const lList *mail_users;
            char mail_subject[1024];
            char mail_body[1024];

            mail_users = lGetList(jep, JB_mail_list);
            snprintf(mail_subject, sizeof(mail_subject), MSG_RU_MAILSUB_SS, mail_type, mail_ids);
            snprintf(mail_body, sizeof(mail_body), MSG_RU_MAILBODY_SSSS, mail_type, mail_ids, hostname, mail_action, mail_type);
            cull_mail(QMASTER, mail_users, mail_subject, mail_body, MSG_RU_MAILTYPE);
         }

         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_RU_MSGFILEINFO, mail_action, mail_type, mail_ids, hostname);

         answer_list_add(answer, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
      }

      /*
       * Trigger the rescheduling of this task
       */
      if (!found) {
         lListElem *pseudo_jr; /* JR_Type */
         u_long32 state = lGetUlong(this_jatep, JAT_state);

         lSetUlong(this_jatep, JAT_job_restarted, 1);

         if (is_manual && host != nullptr && lGetUlong64(host, EH_lt_heard_from) != 0) {
            // The new run must not start before the old run is gone. The old run is killed with
            // the next report of the job from its host. A host which is unknown does not report,
            // waiting for it would block the job, e.g. after qmod -r of the jobs of a host which
            // went down.
            SETBIT(JDEFERRED_REQ, state);
         } else {
            /*
             * Paranoia ...
             */
            CLEARBIT(JDEFERRED_REQ, state);
         }
         lSetUlong(this_jatep, JAT_state, state);

         pseudo_jr = lCreateElem(JR_Type);
         if (pseudo_jr != nullptr) {
            lSetUlong(pseudo_jr, JR_job_number, job_number);
            lSetUlong(pseudo_jr, JR_ja_task_number, task_number);
            lSetUlong(pseudo_jr, JR_failed, SSTATE_AGAIN);
            lSetString(pseudo_jr, JR_err_str, (char *) MSG_RU_JR_ERRSTR);
            lSetString(pseudo_jr, JR_queue_name, lGetString(first_granted_queue, JG_qname));

            // Identify who terminated this run for the accounting record:
            //   - manual qmod -r: <caller_user>@<caller_host>
            //   - automatic (reschedule_unknown / host failure): qmaster@<master-host>
            // Setting it on the pseudo_jr (and not on JAT_joker) confines the marker to this
            // single acct write so it does not leak into the next run of the same ja_task.
            {
               DSTRING_STATIC(dstr_deleted_by, MAX_STRING_SIZE);
               if (caller_user != nullptr && caller_host != nullptr) {
                  sge_dstring_sprintf(&dstr_deleted_by, "%s@%s", caller_user, caller_host);
               } else {
                  sge_dstring_sprintf(&dstr_deleted_by, "qmaster@%s", component_get_qualified_hostname());
               }
               lSetString(pseudo_jr, JR_deleted_by, sge_dstring_get_string(&dstr_deleted_by));
            }

            sge_job_exit(pseudo_jr, jep, this_jatep, monitor, gdi_session);
            lFreeElem(&pseudo_jr);
         }
      }
   }

   DRETURN(ret);
}

/****** qmaster/reschedule/add_to_reschedule_unknown_list() *******************
*  NAME
*     add_to_reschedule_unknown_list() -- add a job/task
*
*  SYNOPSIS
*     lListElem* add_to_reschedule_unknown_list(lListElem *host,
*                                               u_long32 job_number,
*                                               u_long32 task_number,
*                                               u_long32 state)
*
*  FUNCTION
*     This function adds a job/task into the reschedule_unknown list of
*     a host. Jobs contained in this list won't be rescheduled back to
*     that hosts until it is sure that this job/task is not running
*     on that host anymore.
*
*     This mechanism makes it possible to reschedule jobs running on hosts
*     which are in an undefined state (no reports arrive the master).
*
*  INPUTS
*     lListElem *host      - host (EH_Type) where the jok/task was running
*     u_long32 job_number  - job id
*     u_long32 task_number - task id
*     u_long32 state       - state
*
*  RESULT
*     lListElem* - point to the element added into the reschedule_unknown_list
*                  (RU_Type)
*******************************************************************************/
lListElem *
add_to_reschedule_unknown_list(lListElem *host, u_long32 job_number, u_long32 task_number, u_long32 state, u_long64 gdi_session) {
   lListElem *ruep = nullptr;
   DENTER(TOP_LAYER);

   if (host) {
      ruep = lAddSubUlong(host, RU_job_number, job_number, EH_reschedule_unknown_list, RU_Type);

      DPRINTF("RU: ADDED " sge_u32"." sge_u32" to EH_reschedule_unknown_list of host " SFN "\n",
              job_number, task_number, lGetHost(host, EH_name));

      lSetUlong(ruep, RU_task_number, task_number);
      lSetUlong(ruep, RU_state, state);
      {
         lList *answer_list = nullptr;
         sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                         0, 0, lGetHost(host, EH_name), nullptr, nullptr, host, nullptr, nullptr, true, true, gdi_session);
         answer_list_output(&answer_list);
      }
   }

   DRETURN(ruep);
}

/**
 * @brief Find an entry in the reschedule unknown list of a host
 *
 * A host which is not in the exec host list has no reschedule unknown list (CS-3441).
 *
 * @param host host (EH_Type), may be nullptr
 * @param job_number job id
 * @param task_number task id
 *
 * @return the entry (RU_Type), or nullptr if there is none or no host
 */
static lListElem *
get_from_reschedule_unknown_list(const lListElem *host, u_long32 job_number, u_long32 task_number) {
   lListElem *ruep = nullptr;

   DENTER(TOP_LAYER);
   if (host == nullptr) {
      DRETURN(nullptr);
   }
   for_each_rw(ruep, lGetList(host, EH_reschedule_unknown_list)) {
      if (job_number == lGetUlong(ruep, RU_job_number)
          && task_number == lGetUlong(ruep, RU_task_number)) {
         break;
      }
   }

   DRETURN(ruep);
}

/** @brief Remove the reschedule unknown list entries of a host which are done
 *
 * Called after a report message of the host was processed. Removes the entries in state
 * - RESCHEDULE_HANDLE_JR_REMOVE: the final report of the slave task arrived
 * - RESCHEDULE_SKIP_JR_REMOVE: no report of the job arrived. This proves that the job does not
 *   run on the host any more only if the message contained the reports of all jobs on the host.
 *   A message with only the reports which the execd flushed after job events does not, removing
 *   the entry then would lose the kill of the old run of a rescheduled job (CS-3076).
 *
 * @param host the host (EH_Type)
 * @param all_jobs_reported true if the message contained a complete job report
 * @param gdi_session the GDI session
 */
void
delete_from_reschedule_unknown_list(lListElem *host, bool all_jobs_reported, u_long64 gdi_session) {
   DENTER(TOP_LAYER);

   bool changed = false;
   lList *rulp = lGetListRW(host, EH_reschedule_unknown_list);
   if (rulp) {
      lListElem *thiz, *next;

      next = lFirstRW(rulp);
      while ((thiz = next)) {
         u_long32 state = lGetUlong(thiz, RU_state);

         next = lNextRW(thiz);

         if ((state == RESCHEDULE_SKIP_JR_REMOVE && all_jobs_reported)
             || state == RESCHEDULE_HANDLE_JR_REMOVE) {
            u_long32 job_number = lGetUlong(thiz, RU_job_number);
            u_long32 task_number = lGetUlong(thiz, RU_task_number);

            DPRINTF("RU: REMOVED " sge_u32"." sge_u32" FROM RU LIST\n", job_number, task_number);
            lRemoveElem(rulp, &thiz);
            changed = true;

            // the old run of the task is gone from this host, its new run may start
            if (state == RESCHEDULE_SKIP_JR_REMOVE
                && !has_master_host_entry(rulp, job_number, task_number)) {
               clear_deferred_start_of_task(job_number, task_number, gdi_session);
            }
         }
      }
      if (changed) {
         lList *answer_list = nullptr;

         sge_event_spool(&answer_list, 0, sgeE_EXECHOST_MOD,
                         0, 0, lGetHost(host, EH_name), nullptr, nullptr,
                         host, nullptr, nullptr, true, true, gdi_session);
         answer_list_output(&answer_list);
      }
   }
   DRETURN_VOID;
}

/** @brief Allow the new run of a task rescheduled with qmod -r to start
 *
 * qmod -r sets JDEFERRED_REQ in JAT_state of the task: the scheduler does not dispatch the new run
 * before the old run is gone. The function clears the flag, spools the task and sends an event.
 *
 * @param jep the job (JB_Type)
 * @param jatep the array task (JAT_Type)
 * @param gdi_session the GDI session
 */
void
reschedule_clear_deferred_start(lListElem *jep, lListElem *jatep, u_long64 gdi_session) {
   DENTER(TOP_LAYER);

   u_long32 state = lGetUlong(jatep, JAT_state);
   if (state & JDEFERRED_REQ) {
      u_long32 job_number = lGetUlong(jep, JB_job_number);
      u_long32 task_number = lGetUlong(jatep, JAT_task_number);

      DPRINTF("RU: deferred start of " sge_u32 "." sge_u32 " ends\n", job_number, task_number);
      CLEARBIT(JDEFERRED_REQ, state);
      lSetUlong(jatep, JAT_state, state);

      lList *answer_list = nullptr;
      sge_event_spool(&answer_list, 0, sgeE_JATASK_MOD, job_number, task_number, nullptr, nullptr,
                      nullptr, jep, jatep, nullptr, true, true, gdi_session);
      answer_list_output(&answer_list);
   }

   DRETURN_VOID;
}

/** @brief Allow the new runs of the tasks whose old run was on a host to start
 *
 * Called when a host becomes unknown or is deleted. An unknown host does not report, the kill of
 * the old run of a task rescheduled with qmod -r is not sent before the host is back. Waiting for
 * it would block the task.
 *
 * @param host the host (EH_Type)
 * @param gdi_session the GDI session
 */
void
reschedule_clear_deferred_starts_of_host(const lListElem *host, u_long64 gdi_session) {
   DENTER(TOP_LAYER);

   const lListElem *ruep;
   for_each_ep(ruep, lGetList(host, EH_reschedule_unknown_list)) {
      if (is_master_host_entry(ruep)) {
         u_long32 job_number = lGetUlong(ruep, RU_job_number);
         u_long32 task_number = lGetUlong(ruep, RU_task_number);
         clear_deferred_start_of_task(job_number, task_number, gdi_session);
      }
   }

   DRETURN_VOID;
}

/** @brief Was a reschedule unknown list entry added for the old run of the master task?
 *
 * The entries for the host of the master task (or of a sequential job) start in one of the
 * RESCHEDULE_SKIP_JR* states, the entries for the slave hosts of a parallel job in one of the
 * RESCHEDULE_HANDLE_JR* states.
 *
 * @param ruep the entry (RU_Type)
 * @return true if the entry is one for the host of the master task
 */
static bool
is_master_host_entry(const lListElem *ruep) {
   DENTER(TOP_LAYER);
   u_long32 state = lGetUlong(ruep, RU_state);
   bool ret = state == RESCHEDULE_SKIP_JR_REMOVE || state == RESCHEDULE_SKIP_JR_SEND_ACK
              || state == RESCHEDULE_SKIP_JR;
   DRETURN(ret);
}

/** @brief Has a reschedule unknown list an entry for the old run of the master task of a task?
 *
 * A sequential job gets two entries on its host, one from the reschedule and one from the commit of
 * the rescheduled task.
 *
 * @param rulp the reschedule unknown list of a host (RU_Type)
 * @param job_number the job id
 * @param task_number the array task id
 * @return true if the list has such an entry
 */
static bool
has_master_host_entry(const lList *rulp, u_long32 job_number, u_long32 task_number) {
   DENTER(TOP_LAYER);
   const lListElem *ruep;
   for_each_ep(ruep, rulp) {
      if (lGetUlong(ruep, RU_job_number) == job_number
          && lGetUlong(ruep, RU_task_number) == task_number && is_master_host_entry(ruep)) {
         DRETURN(true);
      }
   }
   DRETURN(false);
}

/** @brief Allow the new run of a task rescheduled with qmod -r to start
 *
 * @param job_number the job id
 * @param task_number the array task id
 * @param gdi_session the GDI session
 */
static void
clear_deferred_start_of_task(u_long32 job_number, u_long32 task_number, u_long64 gdi_session) {
   DENTER(TOP_LAYER);

   lListElem *jep = lGetElemUlongRW(*ocs::DataStore::get_master_list(SGE_TYPE_JOB), JB_job_number,
                                    job_number);
   if (jep != nullptr) {
      lListElem *jatep = lGetElemUlongRW(lGetList(jep, JB_ja_tasks), JAT_task_number, task_number);
      if (jatep != nullptr) {
         reschedule_clear_deferred_start(jep, jatep, gdi_session);
      }
   }

   DRETURN_VOID;
}

/****** qmaster/reschedule/update_reschedule_unknown_list() *******************
*  NAME
*     update_reschedule_unknown_list() -- check entries in sublist
*
*  SYNOPSIS
*     void update_reschedule_unknown_list(lListElem *host)
*
*  FUNCTION
*     This function checks and changes the state field of the elements
*     contained in the reschedule_unknown_list of a host. The state field
*     containes information about the current protocol state between the
*     master and a execution daemon for a job/task.
*
*  INPUTS
*     lListElem *host - host (EH_Type)
*******************************************************************************/
void
update_reschedule_unknown_list(lListElem *host, u_long64 gdi_session) {
   lListElem *ruep;

   DENTER(TOP_LAYER);
   if (host) {
      bool changed = false;
      for_each_rw(ruep, lGetList(host, EH_reschedule_unknown_list)) {
         u_long32 state = lGetUlong(ruep, RU_state);

         if (state == RESCHEDULE_SKIP_JR_SEND_ACK) {
            lSetUlong(ruep, RU_state, RESCHEDULE_SKIP_JR_REMOVE);
            changed = true;
         } else if (state == RESCHEDULE_SKIP_JR) {
            lSetUlong(ruep, RU_state, RESCHEDULE_SKIP_JR_SEND_ACK);
            changed = true;
         }
      }

      if (changed) {
         lList *answer_list = nullptr;
         sge_event_spool(nullptr, 0, sgeE_EXECHOST_MOD, 0, 0, lGetHost(host, EH_name), nullptr, nullptr,
                         host, nullptr, nullptr, true, true, gdi_session);
         answer_list_output(&answer_list);
      }
   }
   DRETURN_VOID;
}

/****** qmaster/reschedule/skip_restarted_job() *******************************
*  NAME
*     skip_restarted_job() -- What should we do with a job report?
*
*  SYNOPSIS
*     u_long32 skip_restarted_job(lListElem *host, lListElem *job_report,
*                                 u_long32 job_number, u_long32 task_number)
*
*  FUNCTION
*     This function is used within the master daemon at the place where
*     job reports arrive from the execd's. The function returns an integer
*     which indicates what to do with a job report and which steps are
*     necessary to interfere in the protocol between master and execd.
*     In following situation it is necessary to interfere in the protocol:
*
*     (1) job A was scheduled to host X
*     (2) All queues of host X went into unknown state because
*         of network problems.
*     (3) automatic rescheduling mechanism decided to put the job A
*         back into the list of pending jobs
*     (4) job A was scheduled to host Y
*     (5) host X came back and sends reports for job A
*
*     => now we have to ignore all reports from host X
*     => kill the old instance of job A
*     => make sure that no old stuff remains
*
*  INPUTS
*     lListElem *host       - host (EH_Type)
*     lListElem *job_report - job report (JR_Type)
*     u_long32 job_number   - job id
*     u_long32 task_number  - array task id
*
*  RESULT
*     u_long32 - what should we do?
*         0 => process the job report
*        >0 => skip the job report
*              2 -> try to kill the job
*              3 -> send an ack to execd (job will be removed from filesystem)
*
*******************************************************************************/
u_long32
skip_restarted_job(lListElem *host, lListElem *job_report, u_long32 job_number, u_long32 task_number) {
   lListElem *ruep;
   u_long32 ret = 0;
   DENTER(TOP_LAYER);

   for_each_rw(ruep, lGetList(host, EH_reschedule_unknown_list)) {
      if (lGetUlong(ruep, RU_job_number) == job_number
          && lGetUlong(ruep, RU_task_number) == task_number) {
         u_long32 state = lGetUlong(ruep, RU_state);

         if (state == RESCHEDULE_SKIP_JR_REMOVE) {
            lSetUlong(ruep, RU_state, RESCHEDULE_SKIP_JR);
            ret = 2;
         } else if (state == RESCHEDULE_SKIP_JR_SEND_ACK
                    || state == RESCHEDULE_SKIP_JR) {
            if (lGetUlong(job_report, JR_state) == JEXITING) {
               ret = 3;
            } else {
               ret = 1;
               DPRINTF("RU: GOT JR\n");
            }
         }
         break;
      }
   }

   DRETURN(ret);
}

/****** qmaster/reschedule/update_reschedule_unknown_list_for_job() ***********
*  NAME
*     update_reschedule_unknown_list_for_job() -- check and change state
*
*  SYNOPSIS
*     void update_reschedule_unknown_list_for_job(lListElem *host,
*                                                 u_long32 job_number,
*                                                 u_long32 task_number)
*
*  FUNCTION
*     This function is used to keep the state field up to date which is
*     contained in the reschedule_unknown_list entries. Only entries added for
*     parallel jobs will be changed.
*
*
*  INPUTS
*     lListElem *host      - host (EH_Type)
*     u_long32 job_number  - job id
*     u_long32 task_number - task id
*******************************************************************************/
void
update_reschedule_unknown_list_for_job(lListElem *host, u_long32 job_number, u_long32 task_number) {
   lListElem *ruep;

   DENTER(TOP_LAYER);

   if (host) {
      for_each_rw(ruep, lGetList(host, EH_reschedule_unknown_list)) {
         if (lGetUlong(ruep, RU_job_number) == job_number
             && lGetUlong(ruep, RU_task_number) == task_number) {
            if (lGetUlong(ruep, RU_state) == RESCHEDULE_HANDLE_JR_WAIT) {

               lSetUlong(ruep, RU_state, RESCHEDULE_HANDLE_JR_REMOVE);
               DPRINTF("RU: DECREMENTED PE-TAG OF " sge_u32 "." sge_u32"\n", job_number, task_number);
            }
            break;
         }
      }
   }
   DRETURN_VOID;
}

/****** qmaster/reschedule/update_reschedule_unknown_timout_values() **********
*  NAME
*     update_reschedule_unknown_timout_values() -- change cached timeout value
*
*  SYNOPSIS
*     void update_reschedule_unknown_timout_values(const char *config_name)
*
*  FUNCTION
*     This functions changes all reschedule unknown values cached within
*     the exec host objects. 'config_name' may either be 'global' or
*     the name of a local configuration.
*
*  INPUTS
*     const char *config_name - configuration name
*
*  RESULT
*     void - none
******************************************************************************/
void
update_reschedule_unknown_timout_values(const char *config_name) {
   lListElem *host = nullptr;
   lList *master_exechost_list = *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST);

   DENTER(TOP_LAYER);

   if (strcmp(SGE_GLOBAL_NAME, config_name) == 0) {
      lListElem *global_exechost_elem = nullptr;
      lListElem *template_exechost_elem = nullptr;

      global_exechost_elem = host_list_locate(master_exechost_list, SGE_GLOBAL_NAME);
      template_exechost_elem = host_list_locate(master_exechost_list, SGE_TEMPLATE_NAME);

      for_each_rw(host, master_exechost_list) {
         if ((host != global_exechost_elem) && (host != template_exechost_elem)) {
            update_reschedule_unknown_timeout(host);
         }
      }
   } else if (strcmp(SGE_TEMPLATE_NAME, config_name) != 0) {
      host = host_list_locate(master_exechost_list, config_name);
      update_reschedule_unknown_timeout(host);
   }

   DRETURN_VOID;
}

/****** qmaster/reschedule/update_reschedule_unknown_timeout() ****************
*  NAME
*     update_reschedule_unknown_timeout() -- Cache the timeout value in host
*
*  SYNOPSIS
*     void update_reschedule_unknown_timeout(lListElem *host)
*
*  FUNCTION
*     The Function copies the timout value of the global/local configuration
*     for a certain host within the exec host object.
*
*  INPUTS
*     lListElem *host - exec host (EH_Type)
*
*  RESULT
*     void - none
******************************************************************************/
static void
update_reschedule_unknown_timeout(lListElem *host) {
   DENTER(TOP_LAYER);

   if (host != nullptr) {
      lListElem *conf_entry = nullptr; /* CF_Type */
      const char *hostname = lGetHost(host, EH_name);
      u_long32 timeout = lGetUlong(host, EH_reschedule_unknown);

      conf_entry = sge_get_configuration_entry_by_name(hostname, "reschedule_unknown");
      if (conf_entry != nullptr) {
         const char *value = lGetString(conf_entry, CF_value);

         if (parse_ulong_val(nullptr, &timeout, TYPE_TIM, value, nullptr, 0) == 0) {
            ERROR(MSG_OBJ_RESCHEDULEUNKN_SS, hostname, value);
            timeout = 0;
         }

         lFreeElem(&conf_entry);
      } else {
         timeout = 0;
      }

      DPRINTF("%s: reschedule_unknown timeout for host " SFN " is " sge_u32 "\n", __func__, hostname, timeout);

      lSetUlong(host, EH_reschedule_unknown, timeout);
   } else {
      DPRINTF("%s: host == nullptr\n", __func__);
   }

   DRETURN_VOID;
}

/****** qmaster/reschedule/reschedule_unknown_timeout() ***********************
*  NAME
*     reschedule_unknown_timeout() -- return the time to wait before resch.
*
*  SYNOPSIS
*     u_long32 reschedule_unknown_timeout(lListElem *hep)
*
*  FUNCTION
*     This function returns the time to wait before rescheduling of
*     jobs running in hep will be initiated.
*
*  INPUTS
*     lListElem *hep - host (EH_Type)
*
*  RESULT
*     u_long32 - time in seconds
*******************************************************************************/
static u_long32
reschedule_unknown_timeout(lListElem *hep) {
   static int not_init = 1;
   u_long32 timeout = 0;
   const char *host = nullptr;

   DENTER(TOP_LAYER);

   host = lGetHost(hep, EH_name);
   timeout = lGetUlong(hep, EH_reschedule_unknown);

   /* cache reschedule_unknown parameter in execd host to prevent host name resolving */
   if (mconf_is_new_config() || not_init) {
      lListElem *conf_entry = nullptr;

      if ((conf_entry = sge_get_configuration_entry_by_name(host, "reschedule_unknown")) != nullptr) {
         if (parse_ulong_val(nullptr, &timeout, TYPE_TIM, lGetString(conf_entry, CF_value), nullptr, 0) == 0) {
            ERROR(MSG_OBJ_RESCHEDULEUNKN_SS, host, lGetString(conf_entry, CF_value));
            timeout = 0;
         }

         lFreeElem(&conf_entry);
      }

      DPRINTF("%s: reschedule_unknown timeout for host %s is " sge_u32"\n", __func__, host, timeout);

      lSetUlong(hep, EH_reschedule_unknown, timeout);

      not_init = 0;
   }

   DRETURN(timeout);
}


/****** qmaster/reschedule/reschedule_unknown_trigger() ***********************
*  NAME
*     reschedule_unknown_trigger() -- wind up timer for auto rescheduling
*
*  SYNOPSIS
*     void reschedule_unknown_trigger(lListElem *hep)
*
*  FUNCTION
*     This function winds up a timer used to trigger the automatic
*     rescheduling mechanism for a certain host. The initial timout value
*     will be the "reschedule_unknown" value in the global/local configuration
*     plus some time added with the reschedule_add_additional_time() function
*
*  INPUTS
*     lListElem *hep - host EH_Type
******************************************************************************/
void
reschedule_unknown_trigger(lListElem *hep) {
   u_long64 timeout;

   DENTER(TOP_LAYER);

   timeout = sge_gmt32_to_gmt64(reschedule_unknown_timeout(hep));

   if (timeout) {
      const char *host = lGetHost(hep, EH_name);
      u_long64 when = sge_get_gmt64() + timeout + add_time;
      te_event_t ev = nullptr;

      DPRINTF("RU: Autorescheduling enabled for host " SFN ". (" sge_u64 " µsec)\n", host, timeout + add_time);

      ev = te_new_event(when, TYPE_RESCHEDULE_UNKNOWN_EVENT, ONE_TIME_EVENT, timeout, 0, host);
      te_add_event(ev);
      te_free_event(&ev);
   }
   DRETURN_VOID;
}

/****** qmaster/reschedule/reschedule_add_additional_time() *******************
*  NAME
*     reschedule_add_additional_time() -- set additional time to wait before r.
*
*  SYNOPSIS
*     void reschedule_add_additional_time(u_long32 time)
*
*  FUNCTION
*     This function sets a time value which will be added to the
*     "reschedule_unknown" time. The master will wait this time after
*     a host went into unknown state before it initiates rescheduling of jobs
*
*  INPUTS
*     u_long32 time - time in seconds
******************************************************************************/
void
reschedule_add_additional_time(u_long64 time) {
   DENTER(TOP_LAYER);
   add_time = time;
   DRETURN_VOID;
}

void
remove_from_reschedule_unknown_list(lListElem *host, u_long32 job_number, u_long32 task_number, u_long64 gdi_session) {
   DENTER(TOP_LAYER);
   if (host) {
      lList *unknown_list = lGetListRW(host, EH_reschedule_unknown_list);
      lListElem *elem;

      for_each_rw(elem, unknown_list) {
         if (lGetUlong(elem, RU_job_number) == job_number &&
             lGetUlong(elem, RU_task_number) == task_number) {
            break;
         }
      }

      if (elem != nullptr) {
         lRemoveElem(unknown_list, &elem);
         sge_event_spool(nullptr, 0, sgeE_EXECHOST_MOD,
                         0, 0, lGetHost(host, EH_name), nullptr, nullptr,
                         host, nullptr, nullptr, true, true, gdi_session);
      }
   }

   DRETURN_VOID;
}

void
remove_from_reschedule_unknown_lists(u_long32 job_number, u_long32 task_number, u_long64 gdi_session) {
   lListElem *host;

   DENTER(TOP_LAYER);

   for_each_rw(host, *ocs::DataStore::get_master_list_rw(SGE_TYPE_EXECHOST)) {
      remove_from_reschedule_unknown_list(host, job_number, task_number, gdi_session);
   }

   DRETURN_VOID;
}

