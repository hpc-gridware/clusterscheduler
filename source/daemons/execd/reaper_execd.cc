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
 *  Portions of this software are Copyright (c) 2011-2012 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/types.h>
#include <cerrno>
#include <cfloat>
#include <vector>

#include <pwd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <grp.h>

#include "uti/config_file.h"
#include "uti/sge_afsutil.h"
#include "uti/sge_bitfield.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_signal.h"
#include "uti/sge_spool.h"
#include "uti/sge_stdio.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/config.h"
#include "sgeobj/ocs_Job.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_usage.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/ocs_Binding.h"

#include "gdi/ocs_gdi_security.h"

#include "spool/classic/read_write_job.h"

#include "sge.h"
#include "symbols.h"
#include "admin_mail.h"
#include "mail.h"
#include "exec_job.h"
#include "tmpdir.h"
#include "sge_job_qmaster.h"
#include "execution_states.h"
#include "sge_load_sensor.h"
#include "execd.h"
#include "reaper_execd.h"
#include "execd_signal_queue.h"
#include "job_report_execd.h"
#include "load_avg.h"
#include "msg_common.h"
#include "msg_daemons_common.h"
#include "msg_execd.h"
#include "sge_io.h"
#include "ocs_execd_systemd.h"

#if defined(BINDING_SOLARIS)
#  include "uti/sge_uidgid.h"
#  include <sys/processor.h>
#  include <sys/types.h>
#  include <sys/pset.h>
#endif 

#ifdef COMPILE_DC
#  include "ptf.h"
static void unregister_from_ptf(u_long32 jobid, u_long32 jataskid, const char *pe_task_id, lListElem *jr,
                                bool registered_at_ptf);
#endif

static bool ocs_task_registered_at_ptf(u_long32 task_status);
static int clean_up_job(lListElem *jr, int failed, int signal, int is_array, const lListElem *ja_task,
                        const char *job_owner, bool registered_at_ptf);
static void convert_attribute(lList **cflpp, lListElem *jr, const char *name, u_long32 udefau);
static int extract_ulong_attribute(lList **cflpp, const char *name, u_long32 *valuep);

static lListElem *execd_job_failure(lListElem *jep, lListElem *jatep, lListElem *petep, const char *error_string, int general, int failed);
static int read_dusage(lListElem *jr, const char *jobdir, u_long32 job_id, u_long32 ja_task_id, const char *pe_task_id, int failed);
static void build_derived_final_usage(lListElem *jr, u_long32 job_id, u_long32 ja_task_id, const char *pe_task_id);

static void examine_job_task_from_file(int startup, char *dir, lListElem *jep, lListElem *jatep, lListElem *petep, const std::vector<pid_t> &pids);

static void clean_up_binding(char* binding);
static void reaper_finish_job_scope(lListElem *jr, const lListElem *jep, const lListElem *jatep,
                                    const lListElem *petep);
/* TODO: global c file with #define JAPI_SINGLE_SESSION_KEY "JAPI_SSK" */
static const char *JAPI_SINGLE_SESSION_KEY = "JAPI_SSK";

/*****************************************************************************
 This code is used only by execd.
 Execd has gotten a SIGCLD or execd starts up.
 Look whether there are finished jobs. Report them to the qmaster.
 Our input is what shepherd wrote to the directory of the job:
 "<execd_spool>/active_jobs/<jobnumber>/".

 "error"-file  errors detected by shepherd
 "trace"-file  information only interesting for sge programmers
 "usage"-file  usage of job (man getrusage)
 "pid"-file    pid of shepherd; can be used to look into the process table

 If everything is done we can remove the job directory.
 We also enable or disable delayed reporting for a job here. (Ref CR6888406 for why).
 It is enabled for jobs which:
  - have been started via qsub -sync/DRMAA and
  - submission time is before the qmaster restarted or if qmaster is currently down
  
 ****************************************************************************/
int sge_reap_children_execd(int max_count, bool is_qmaster_down)
{
   pid_t pid = 999;
   int exit_status, child_signal, core_dumped, failed;
   u_long32 jobid, jataskid;
   const lListElem *jep;
   lListElem *petep = nullptr, *jatep = nullptr;

   int status;
   int reap_count = 0;

   DENTER(TOP_LAYER);
   DPRINTF("========================REAPER======================\n");

   pid = 999;
   if (max_count < 1) {
      max_count = 1;
   }

   while (pid > 0) {
      if (reap_count >= max_count) {
         DPRINTF("max. reap count is reached - returning. reaped " sge_u32 " childs.\n", reap_count);
         return 1;
      }

      exit_status = child_signal = core_dumped = failed = 0;

      pid = waitpid(-1, &status, WNOHANG);

      if (pid == 0) {
         DPRINTF("pid==0 - no stopped or exited children\n");
         break;
      }

      if (pid == -1) {
         DPRINTF("pid==-1 - no children not previously waited for\n");
         break;
      }

      if (WIFSTOPPED(status)) {
         DPRINTF("PID %d WIFSTOPPED\n", pid);
         continue;
      }

#ifdef WIFCONTINUED
      if (WIFCONTINUED(status)) {
         DPRINTF("PID %d WIFCONTINUED\n", pid);
         continue;
      }
#endif

      if (WIFSIGNALED(status)) {
         child_signal = WTERMSIG(status);
#ifdef WCOREDUMP
         core_dumped = WCOREDUMP(status);
#else
         core_dumped = status & 80;
#endif
         failed = ESSTATE_DIED_THRU_SIGNAL;
      } else if (WIFEXITED(status)) {
         exit_status = WEXITSTATUS(status);
         if (exit_status)
            failed = ESSTATE_SHEPHERD_EXIT;
      } else {
         /* not signaled and not exited - so what else happened with this guy? */
         WARNING(MSG_WAITPIDNOSIGNOEXIT_PI, pid, status);
         continue;
      }

      /* increase reaped job counter */ 
      reap_count++;

      /* search whether it was a job or one of its tasks */
      for_each_ep(jep, *ocs::DataStore::get_master_list(SGE_TYPE_JOB)) {
         int Break = 0;
   
         petep = nullptr;
         for_each_rw (jatep, lGetList(jep, JB_ja_tasks)) {
            if ((int)lGetUlong(jatep, JAT_pid) == pid) {
               petep = nullptr;
               Break = 1;
               break;
            }
            
            for_each_rw (petep, lGetList(jatep, JAT_task_list)) {
               if ((int)lGetUlong(petep, PET_pid) == pid) {
                  break;
               }
            }
            
            if (petep) {
               Break = 1;
               break;
            }
         }
         if (Break) {
            break;
         }
      }

      /* was it a job ? */
      if (jep && jatep) {
         lListElem *jr;

         jobid = lGetUlong(jep, JB_job_number);
         jataskid = lGetUlong(jatep, JAT_task_number);
   
         if (child_signal)
            ERROR(MSG_SHEPHERD_VSHEPHERDOFJOBWXDIEDTHROUGHSIGNALYZ_SUUSI, (petep ? MSG_SLAVE : "" ), jobid, jataskid, core_dumped ? MSG_COREDUMPED: "", child_signal);

         if (exit_status) {
            ERROR(MSG_SHEPHERD_WSHEPHERDOFJOBXYEXITEDWITHSTATUSZ_SUUI, (petep ? MSG_SLAVE : "" ), jobid, jataskid, exit_status);
         }

         /* 
          *  seek job report for this job it must be contained in job report
          *  if not it should be a job kept with SGE_KEEP_ACTIVE (without
          *  keeping job object itself)
          */
         DPRINTF("Job: " sge_u32 ", JA-Task: " sge_u32 ", PE-Task: %s\n", jobid, jataskid,
            petep != nullptr ? lGetString(petep, PET_id) : "");
         if (!(jr=get_job_report(jobid, jataskid, petep != nullptr ? lGetString(petep, PET_id) : nullptr))) {
            ERROR(MSG_JOB_MISSINGJOBXYINJOBREPORTFOREXITINGJOBADDINGIT_UU, jobid, jataskid);
            if (petep != nullptr) {
               jr = add_job_report(jobid, jataskid, lGetString(petep, PET_id), jep);
            } else {
               jr = add_job_report(jobid, jataskid, nullptr, jep);
            }
         }

         /* when restarting execd it happens that cleanup_old_jobs()
            has already cleaned up this job */
         if (lGetUlong(jr, JR_state) == JEXITING) {
            DPRINTF("State of job " sge_u32 " already changed to JEXITING\n", jobid);
            continue;
         }

         lSetUlong(jr, JR_state, JEXITING);

         // the state before it becomes JEXITING tells whether the PTF knows the task
         const bool registered_at_ptf = ocs_task_registered_at_ptf(petep != nullptr ? lGetUlong(petep, PET_status)
                                                                                    : lGetUlong(jatep, JAT_status));
         if(petep != nullptr) {
            lSetUlong(petep, PET_status, JEXITING);
         } else {
            lSetUlong(jatep, JAT_status, JEXITING);
         }

         clean_up_job(jr, failed, exit_status, job_is_array(jep), jatep, lGetString(jep, JB_owner), registered_at_ptf);

         reaper_finish_job_scope(jr, jep, jatep, petep);

         /* set JR_delay_report true if the job is a JAPI/DRMAA job ... 
          * -sync/DRMAA jobs have unique session key, qsub jobs have JAPI_SSK
          *  and other clients have null keys as they are not set anywhere
          * We also check if the sync client was started before the qmaster
          * recovered or qmaster is down now, which means the qsub -sync/DRMAA client needs to yet
          * collect the exit status!
          */
         if (lGetString(jep, JB_session) && strncmp(lGetString(jep, JB_session), JAPI_SINGLE_SESSION_KEY, 8) != 0 && 
               (is_qmaster_down || lGetUlong64(jep, JB_submission_time) < sge_get_qmrestart_time())) {
            lSetBool(jr, JR_delay_report, true);
            INFO(MSG_EXECD_ENABLEDELEAYDREPORTINGFORJOB_U, jobid);
         } else {
            lSetBool(jr, JR_delay_report, false);
         }

         flush_job_report(jr);

      } else  if (sge_ls_stop_if_pid(pid)) {
         if (child_signal) {
            ERROR(MSG_STATUS_LOADSENSORDIEDWITHSIGNALXY_SI, core_dumped ? MSG_COREDUMPED: "", child_signal);
         } else {
            WARNING(MSG_STATUS_LOADSENSOREXITEDWITHEXITSTATUS_I, exit_status);
         }
      } else {
         if (child_signal) {
            ERROR(MSG_STATUS_MAILERDIEDTHROUGHSIGNALXY_SI, core_dumped ? MSG_COREDUMPED : "", child_signal);
         } else if (exit_status) {
            ERROR(MSG_STATUS_MAILEREXITEDWITHEXITSTATUS_I, exit_status);
         }
      }
   }
   DPRINTF("reaped " sge_u32 " childs - no child remaining\n", reap_count);

   DRETURN(0);
}

/**
 * @brief Tell whether a job or PE task in the given state has been registered at the PTF
 *
 * notify_ptf() registers a task once its shepherd has written the additional group id, and that
 * is what moves it from JWAITING4OSJID to JRUNNING; at startup job_initialize_job() registers the
 * tasks spooled as JRUNNING again before any of them is cleaned up. A task that is still JIDLE or
 * JWAITING4OSJID has never been registered.
 *
 * @param task_status the JAT_status or PET_status of the task before it was marked as exiting
 * @return true if the PTF has to know the task, false if it never registered it
 */
static bool
ocs_task_registered_at_ptf(const u_long32 task_status) {
   return task_status != JIDLE && task_status != JWAITING4OSJID;
}

#ifdef COMPILE_DC
/**
 * @brief Unregister a job from the PTF and put its final usage into the job report
 *
 * The PTF does not know a task that ended before notify_ptf() could register it: do_ck_to_do()
 * polled for the additional group id file before the shepherd had written it, and the reaper,
 * which runs later in the same do_ck_to_do(), found the task already ended. Such a task has no PTF
 * usage, its usage comes from the usage file of the shepherd, so there is nothing to warn about.
 * Under load the gap between the poll and the reaper can last long enough for a task of a second
 * or more to fall into it, so the task's age (the warning used to be omitted for tasks younger than
 * 2 seconds) cannot tell this case apart; the task state can. A task that was registered and is
 * unknown to the PTF still gets the warning.
 *
 * @param job_id the job
 * @param ja_task_id the array task
 * @param pe_task_id the PE task, or nullptr for the array task itself
 * @param jr the job report that receives the usage
 * @param registered_at_ptf whether the task has been registered at the PTF, see ocs_task_registered_at_ptf()
 */
static void unregister_from_ptf(const u_long32 job_id, const u_long32 ja_task_id,
                                const char *pe_task_id, lListElem *jr, const bool registered_at_ptf) {
   DENTER(TOP_LAYER);

   lList *usage = nullptr;
   const int ptf_error = ptf_job_complete(job_id, ja_task_id, pe_task_id, &usage);
   if (ptf_error) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      if (registered_at_ptf) {
         WARNING(MSG_JOB_REAPINGJOBXPTFCOMPLAINSY_SS, job_get_id_string(job_id, ja_task_id, pe_task_id, &dstr_error),
                 ptf_errstr(ptf_error));
      } else {
         DPRINTF("job %s ended before it was registered at the PTF: %s\n",
                 job_get_id_string(job_id, ja_task_id, pe_task_id, &dstr_error), ptf_errstr(ptf_error));
      }
   } else {
      if (usage) {
         lXchgList(jr, JR_usage, &usage);
         lFreeList(&usage);
      }
   }

   DRETURN_VOID;
}
#endif

/************************************************************************
   This is the job clean up and report function. We design this function
   to be as independent from the execd as possible. Maybe we want to 
   make an extra executable later. We have another function cleaning up jobs
   (execd_job_start_failure). This function is called if the job starting 
   failed. At this time there is no config-file present.

   jobid = id of job to reap
   failed = indicates a failure of job execution, see shepherd_states.h
 ************************************************************************/
/** @brief The version the qmaster gave the queue instance a job report names
 *
 * An administrator mail which is sent only once is suppressed per queue instance and sent
 * again as soon as that queue instance changes. The queue version is what tells a change:
 * the qmaster increases it whenever the configuration or the state of the queue instance
 * changes, and the scheduler stores it in the granted destination list of the job, so it is
 * at hand here without asking the qmaster for it.
 *
 * @param jr      the job report, which names the queue the failure is attributed to
 * @param ja_task the array task of the job, may be nullptr
 * @return the version of that queue instance, or 0 when it cannot be determined
 */
static u_long32
reaper_get_qversion(const lListElem *jr, const lListElem *ja_task) {
   DENTER(TOP_LAYER);

   u_long32 ret = 0;
   const char *qname = lGetString(jr, JR_queue_name);
   if (ja_task != nullptr && qname != nullptr) {
      const lListElem *gdil_ep = lGetSubStr(ja_task, JG_qname, qname,
                                            JAT_granted_destin_identifier_list);
      if (gdil_ep != nullptr) {
         ret = lGetUlong(gdil_ep, JG_qversion);
      }
   }

   DRETURN(ret);
}

/**
 * @brief Finish the systemd scope of a job or pe task which has ended
 *
 * Called after the job (or pe task) and its epilog have ended, and after clean_up_job() has set
 * JR_failed. Reports the OOM killer as the one who deleted the job when it ended the job scope,
 * and resets the failed state of the scope, see ocs::execd::execd_finish_job_scope().
 *
 * @param jr the job report of the job or pe task
 * @param jep the job
 * @param jatep the ja task
 * @param petep the pe task, nullptr for the job itself
 */
static void
reaper_finish_job_scope(lListElem *jr, const lListElem *jep, const lListElem *jatep,
                        const lListElem *petep) {
   DENTER(TOP_LAYER);

#if defined(OCS_WITH_SYSTEMD)
   // the scope name is not spooled, after a restart of sge_execd it has to be built again
   const char *scope_name = petep != nullptr ? lGetString(petep, PET_systemd_scope)
                                             : lGetString(jatep, JAT_systemd_scope);
   std::string scope;
   if (scope_name != nullptr) {
      scope = scope_name;
   } else if (ocs::execd::execd_use_systemd()) {
      std::string slice;
      DSTRING_STATIC(error_dstr, MAX_STRING_SIZE);
      if (!ocs::Job::job_get_systemd_slice_and_scope(jep, jatep, petep, slice, scope,
                                                     &error_dstr)) {
         scope.clear();
      }
   }

   // The job has run in its scope unless it failed before it was started. A job which did not
   // run might find a failed scope of an earlier job with the same name, which is not its own.
   u_long32 failed = lGetUlong(jr, JR_failed);
   bool job_has_run = failed == 0 || failed == SSTATE_FAILURE_AFTER_JOB ||
                      (failed >= SSTATE_BEFORE_PESTOP && failed <= SSTATE_PROCSET_NOTFREED);

   // When the OOM killer ended the job scope, report it as the one who deleted the job.
   // It is the actual cause, even if sge_execd killed the job for exceeding a limit as well.
   if (!scope.empty() && ocs::execd::execd_finish_job_scope(scope.c_str()) && job_has_run) {
      DSTRING_STATIC(dstr, MAX_STRING_SIZE);
      sge_dstring_sprintf(&dstr, "oom-killer@%s", component_get_qualified_hostname());
      lSetString(jr, JR_deleted_by, sge_dstring_get_string(&dstr));
      DSTRING_STATIC(id_dstr, MAX_STRING_SIZE);
      const char *pe_task_id = petep != nullptr ? lGetString(petep, PET_id) : nullptr;
      WARNING(MSG_EXECD_OOMKILLED_SS,
              job_get_id_string(lGetUlong(jep, JB_job_number), lGetUlong(jatep, JAT_task_number),
                                pe_task_id, &id_dstr), scope.c_str());
   }
#endif

   DRETURN_VOID;
}

/**
 * @brief Clean up after a job or PE task has ended and put its exit state and usage into the job report
 *
 * @param jr the job report of the job or PE task
 * @param failed the failure state of the job execution, see shepherd_states.h
 * @param shepherd_exit_status the exit status of the shepherd
 * @param is_array whether the job is an array job, for the administrator mail
 * @param ja_task the array task, or nullptr
 * @param job_owner the owner of the job, for the administrator mail
 * @param registered_at_ptf whether the task has been registered at the PTF, see ocs_task_registered_at_ptf()
 * @return 0 on success, -1 on invalid parameters
 */
static int clean_up_job(lListElem *jr, int failed, int shepherd_exit_status,
                        int is_array, const lListElem *ja_task, const char* job_owner,
                        [[maybe_unused]] const bool registered_at_ptf)
{
   char* binding;
   dstring jobdir = DSTRING_INIT;
   dstring fname  = DSTRING_INIT;

   char id_buffer[MAX_STRING_SIZE];
   dstring id_dstring;

   SGE_STRUCT_STAT statbuf;
   char error[10000];
   FILE *fp;
   u_long32 job_id, job_pid, ckpt_arena, general_failure = 0, ja_task_id;
   const char *pe_task_id = nullptr;
   lListElem *du;

   DENTER(TOP_LAYER);

   sge_dstring_init(&id_dstring, id_buffer, MAX_STRING_SIZE);

   if (jr == nullptr) {
      CRITICAL(SFNMAX, MSG_JOB_CLEANUPJOBCALLEDWITHINVALIDPARAMETERS);
      DRETURN(-1);
   }

   job_id = lGetUlong(jr, JR_job_number);
   ja_task_id = lGetUlong(jr, JR_ja_task_number);
   pe_task_id = lGetString(jr, JR_pe_task_id_str);

   DPRINTF("cleanup for job %s\n", job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));

#ifdef COMPILE_DC
   unregister_from_ptf(job_id, ja_task_id, pe_task_id, jr, registered_at_ptf);
#else
   lDelSubStr(jr, UA_name, USAGE_ATTR_WALLCLOCK, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_CPU, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_MEM, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_IO, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_IOOPS, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_IOW, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_VMEM, JR_usage);
   lDelSubStr(jr, UA_name, USAGE_ATTR_MAXVMEM, JR_usage);
#endif

#if 0  
   /* moved to remove_acked_job_exit() */
   krb_destroy_forwarded_tgt(job_id);
#endif

   /* set directory for job */
   sge_get_active_job_file_path(&jobdir, job_id, ja_task_id, pe_task_id, nullptr);

   if (SGE_STAT(sge_dstring_get_string(&jobdir), &statbuf)) {
      /* This never should happen, cause if we cant create this directory on
         startup we report the job finish immediately */
      ERROR(MSG_JOB_CANTFINDDIRXFORREAPINGJOBYZ_SS, sge_dstring_get_string(&jobdir), job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      sge_dstring_free(&jobdir);       
      return -1;        /* nothing can be done without information */
   }

   /* read config written by exec_job */
   sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "config");
   if (read_config(sge_dstring_get_string(&fname))) {
      /* This should happen very rarely. exec_job() should avoid this 
         condition as far as possible. One possibility for this case is, 
         that the execd dies just after making the jobs active directory. 
         The pain with this case is, that we have not much information
         to report this job to qmaster. */
      ERROR(MSG_JOB_CANTREADCONFIGFILEFORJOBXY_S, job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      lSetUlong(jr, JR_failed, ESSTATE_NO_CONFIG);
      lSetString(jr, JR_err_str, (char *) MSG_SHEPHERD_EXECDWENTDOWNDURINGJOBSTART);

      sge_dstring_free(&fname);
      sge_dstring_free(&jobdir);
      DRETURN(0);
   }

   *error = '\0';

   DTRACE;

   /* job to core binding: on Solaris the processor set have to be deleted
      and the cores have to be freed */ 
      
   binding = get_conf_val("binding");
   clean_up_binding(binding);

   /*
    * look for exit status of shepherd This is the last file the shepherd
    * creates. So if we can find this shepherd terminated normal.
    */
   sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "exit_status");
   if (!(fp = fopen(sge_dstring_get_string(&fname), "r"))) {
      /* 
       * we trust the exit status of the shepherd if it exited regularly
       * otherwise we assume it died before starting the job (if died through signal or
       * job_dir was found during execd startup)
       */
      if (failed == ESSTATE_SHEPHERD_EXIT) {
         failed = shepherd_exit_status;
      } else {
         failed = SSTATE_BEFORE_PROLOG;
      }

      snprintf(error, sizeof(error), MSG_STATUS_ABNORMALTERMINATIONOFSHEPHERDFORJOBXY_S,
               job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      ERROR(SFNMAX, error);
 
      /* 
       * failed = ESSTATE_SHEPHERD_EXIT or exit status of shepherd if we are
       * parent in case we can't open the exit_status file
       */
   } else {
      int fscanf_count, shepherd_exit_status_file;
         
      fscanf_count = fscanf(fp, "%d", &shepherd_exit_status_file);
      FCLOSE_IGNORE_ERROR(fp);
      if (fscanf_count != 1) {
         snprintf(error, sizeof(error), MSG_STATUS_ABNORMALTERMINATIONFOSHEPHERDFORJOBXYEXITSTATEFILEISEMPTY_S,
                  job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
         ERROR(SFNMAX, error);
         /* 
          * If shepherd died through signal assume job was started, else
          * trust exit status
          */
         if (failed == ESSTATE_SHEPHERD_EXIT)
            failed = shepherd_exit_status;
         else
            failed = ESSTATE_NO_EXITSTATUS;
      } else if (failed != ESSTATE_NO_PID)  /* only set during execd startup */
         failed = shepherd_exit_status_file;
         
      /* 
       * failed is content of exit_status file or ESSTATE_NO_PID or real
       * exit status if file can't be read
       */   
   }


   /*
    * failed is:
    *    exit status of shepherd (one of SSTATE_* values)
    *    ESSTATE_DIED_THRU_SIGNAL
    *    ESSTATE_NO_PID 
    */

   if (failed) {
      if (failed == ESSTATE_DIED_THRU_SIGNAL) {
         snprintf(error, sizeof(error), SFNMAX, MSG_SHEPHERD_DIEDTHROUGHSIGNAL);
      } else if (failed == ESSTATE_NO_PID) {
         snprintf(error, sizeof(error), SFNMAX, MSG_SHEPHERD_NOPIDFILE);
      } else {
         snprintf(error, sizeof(error), MSG_SHEPHERD_EXITEDWISSTATUS_IS, failed, get_sstate_description(failed));
      }
   }

   /* look for error file this overrules errors found yet */
   sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "error");
   if ((fp = fopen(sge_dstring_get_string(&fname), "r"))) {
      int n;
      char *new_line;
      if ((n = fread(error, 1, sizeof(error), fp))) {
         /* Non empty error file. The shepherd encounterd a problem. */ 
         if (!failed)
            failed = ESSTATE_UNEXP_ERRORFILE;
         error[n] = '\0';
         /* ensure only first line of error file is in 'error' */
         if ((new_line=strchr(error, '\n')))
            *new_line = '\0';
         DPRINTF("ERRORFILE: %256s\n", error);
      }
      else if (feof(fp)) {
         DPRINTF("empty error file\n");
      } else {
         ERROR(MSG_JOB_CANTREADERRORFILEFORJOBXY_S, job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      }      
      FCLOSE_IGNORE_ERROR(fp);
   } else {
      ERROR(MSG_FILE_NOOPEN_SS, sge_dstring_get_string(&fname), strerror(errno));
      /* There is no error file. */
   }

   DTRACE;

   /*
   ** now that shepherd stops on errors there is no usage file
   ** if the job never ran
   ** but we need a dusage struct because information that has nothing 
   ** to do with the job also goes in there, this should be changed
   ** read_dusage gets the failed parameter to decide what should be there
   */
   if (read_dusage(jr, sge_dstring_get_string(&jobdir), job_id, ja_task_id, pe_task_id, failed)) {
      if (error[0] == '\0') {
         snprintf(error, sizeof(error), MSG_JOB_CANTREADUSAGEFILEFORJOBXY_S, job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
      }
      
      ERROR(SFNMAX, error);
      
      if (!failed) {
         failed = SSTATE_FAILURE_AFTER_JOB;
      }
      
      DTRACE;
   }

   

   /* map system signals into sge signals to make signo's exchangable */
   du=lGetSubStrRW(jr, UA_name, "signal", JR_usage);
   if (du) {
      int signo = (int)lGetDouble(du, UA_value);

      if (signo) {
         int sge_signo;

         /* Job died through a signal */
         snprintf(error, sizeof(error), MSG_JOB_WXDIEDTHROUGHSIGNALYZ_SSI,
                  job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring),
                  sge_sys_sig2str(signo), signo);

         DPRINTF("%s\n", error);
         failed = SSTATE_FAILURE_AFTER_JOB;

         if ((sge_signo=sge_map_signal(signo)) != -1)
            lSetDouble(du, UA_value, (double)sge_signo);
      }

      if ((u_long32)lGetDouble(du, UA_value) == 0xffffffff) {
         if (!failed) {
            failed = SSTATE_FAILURE_AFTER_JOB;
            if (!*error)
               snprintf(error, sizeof(error), SFNMAX, MSG_JOB_CANTREADUSEDRESOURCESFORJOB);
         }
      }
   }
      
   DTRACE;

   /* Be careful: the checkpointing checking is done at the end. It will
    * often override other failure states.
    * If the job finishes, the shepherd must remove the "checkpointed" file
    */  

   sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "checkpointed");
   ckpt_arena = 1;   /* 1 job will be restarted in case of failure *
                      * 2 job will be restarted from ckpt arena    */
   if (!SGE_STAT(sge_dstring_get_string(&fname), &statbuf)) {
      int dummy;

      failed = SSTATE_MIGRATE;
      if ((fp = fopen(sge_dstring_get_string(&fname), "r"))) {
         DPRINTF("found checkpointed file\n");
         if (fscanf(fp, "%d", &dummy)==1) {
            DPRINTF("need restart from ckpt arena\n");
            ckpt_arena = 2;
         }
         FCLOSE_IGNORE_ERROR(fp);
      }   

      sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "job_pid");
      if (!SGE_STAT(sge_dstring_get_string(&fname), &statbuf)) {
         if ((fp = fopen(sge_dstring_get_string(&fname), "r"))) {
            if (!fscanf(fp, sge_u32 , &job_pid))
               job_pid = 0;
            FCLOSE_IGNORE_ERROR(fp);
         } else {
            job_pid = 0;
            ERROR(MSG_JOB_CANTOPENJOBPIDFILEFORJOBXY_S, job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring));
         }
      } else {
         job_pid = 0;
      }
   } else {
      job_pid = 0;
   }

   lSetUlong(jr, JR_job_pid, job_pid);
   
   /* Only used for ckpt jobs: 1 checkpointed, 2 checkpoint in the arena */
   lSetUlong(jr, JR_ckpt_arena, ckpt_arena);

   /* Currently the shepherd doesn't create this file */
   sge_get_active_job_file_path(&fname, job_id, ja_task_id, pe_task_id, "noresources");
   if (!SGE_STAT(sge_dstring_get_string(&fname), &statbuf))
      failed = SSTATE_AGAIN;
   
   /* failed */
   lSetUlong(jr, JR_failed, failed);
   DPRINTF("job report for job " SFN ": failed = %ld\n",
            job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring), failed);
   /* err_str */
   if (*error) {
      lSetString(jr, JR_err_str, error);
      DPRINTF("job report for job " SFN ": err_str = %s\n",
               job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring), error);
   }

   /* the queue instance the failure is attributed to, for the administrator mail */
   u_long32 qversion = reaper_get_qversion(jr, ja_task);

   /* general_failure */
   switch (failed) {
   case SSTATE_BEFORE_PROLOG:
   case SSTATE_CHECK_DAEMON_CONFIG:
   case SSTATE_SYSTEMD_ERROR:

   /* for CR 6252457 this block should be removed, but for a real fix the
      host or queue error detection must be improved
   */
      general_failure = GFSTATE_HOST;
      lSetUlong(jr, JR_general_failure, general_failure);
      job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      break;
   case SSTATE_PROCSET_NOTSET:
   case SSTATE_READ_CONFIG:
   case SSTATE_PROLOG_FAILED:
   case SSTATE_BEFORE_PESTART:
   case SSTATE_PESTART_FAILED:
   case SSTATE_BEFORE_PESTOP:
   case SSTATE_PESTOP_FAILED:
   case SSTATE_BEFORE_EPILOG:
   case SSTATE_EPILOG_FAILED:
      general_failure = GFSTATE_QUEUE;
      lSetUlong(jr, JR_general_failure, general_failure);
      job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      break;
   case SSTATE_ADD_GRP_SET_ERROR:
   case SSTATE_BEFORE_JOB:
   case SSTATE_NO_SHELL:
      {
         int job_caused_failure = 0;
         lListElem *job = nullptr;
         lListElem *ja_task = nullptr;
         lListElem *master_queue = nullptr;

         /* search job and ja_task */
         if (execd_get_job_ja_task(job_id, ja_task_id, &job, &ja_task, false)) {
            master_queue = responsible_queue(job, ja_task, nullptr);
         }

         if ((failed == SSTATE_NO_SHELL) && (job != nullptr) &&
             ((lGetList(job, JB_shell_list) != nullptr) ||
             ((master_queue != nullptr) && JOB_TYPE_IS_BINARY(lGetUlong(job, JB_type))
                                        && JOB_TYPE_IS_NO_SHELL(lGetUlong(job, JB_type))))) {
            job_caused_failure = 1;
         } else if ((failed == SSTATE_NO_SHELL) && (master_queue != nullptr)) {
            char* shell_start_mode = mconf_get_shell_start_mode();
            const char *mode = job_get_shell_start_mode(job, master_queue, shell_start_mode);
            sge_free(&shell_start_mode);

            if (strcmp(mode, "unix_behavior") == 0) {
               job_caused_failure = 1;
            }
         } else if ((failed == SSTATE_BEFORE_JOB) && (job != nullptr) && JOB_TYPE_IS_BINARY(lGetUlong(job, JB_type)) &&
                    !sge_is_file(lGetString(job, JB_script_file))) {
            job_caused_failure = 1;
         } else if (failed == SSTATE_ADD_GRP_SET_ERROR) {
            job_caused_failure = 1;
         }

         general_failure = job_caused_failure ? GFSTATE_JOB : GFSTATE_QUEUE;
         lSetUlong(jr, JR_general_failure, general_failure);
         job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      }
      break;
   /*
   ** if an error occurred where the job 
   ** is source of the failure 
   */
   case SSTATE_OPEN_OUTPUT:
   case SSTATE_NO_CWD:
   case SSTATE_AFS_PROBLEM:
   case SSTATE_APPERROR:
      general_failure = GFSTATE_JOB;
      lSetUlong(jr, JR_general_failure, general_failure);
      job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      break;
   /*
   ** if an error occurred after the job has been run
   ** it is not as serious
   */
   case SSTATE_PROCSET_NOTFREED:
      general_failure = GFSTATE_NO_HALT;
      lSetUlong(jr, JR_general_failure, general_failure);
      job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      break;
   /*
   ** these are shepherd error conditions met by the execd
   */
   case ESSTATE_NO_CONFIG:
   case ESSTATE_NO_PID:
   case ESSTATE_DIED_THRU_SIGNAL:
   case ESSTATE_SHEPHERD_EXIT:
   case ESSTATE_NO_EXITSTATUS:
   case ESSTATE_UNEXP_ERRORFILE:
   case ESSTATE_UNKNOWN_JOB:
      /*
      ** test for admin mail here
      */
      general_failure = GFSTATE_NO_HALT;
      lSetUlong(jr, JR_general_failure, general_failure);
      job_related_adminmail(EXECD, jr, is_array, job_owner, qversion);
      break;
   default: 
      general_failure = GFSTATE_NO_HALT;
      /*
      ** this is no error, because not all failures apply to general_failure
      */
      break;
   } /* switch */
   
   lSetUlong(jr, JR_general_failure, general_failure);
   DPRINTF("job report for job " SFN ": general_failure = %ld\n",
           job_get_id_string(job_id, ja_task_id, pe_task_id, &id_dstring), general_failure);

   sge_dstring_free(&fname);
   sge_dstring_free(&jobdir);

   DRETURN(0);
}

static void
write_failed_info(u_long32 job_id, u_long32 ja_task_id, const char *pe_task_id, const lListElem *jr) {
   DSTRING_STATIC(dstr_filename, SGE_PATH_MAX);
   DSTRING_STATIC(dstr_failed, MAX_STRING_SIZE);
   sge_get_active_job_file_path(&dstr_filename, job_id, ja_task_id, pe_task_id, "failed");
   sge_dstring_sprintf(&dstr_failed, sge_u32 ":" SFN2 "\n",
                       lGetUlong(jr, JR_failed), lGetString(jr, JR_err_str));
   sge_string2file(sge_dstring_get_string(&dstr_failed), sge_dstring_strlen(&dstr_failed),
                   sge_dstring_get_string(&dstr_filename), 0600);
}

/** @brief Delete a finished job's directory once qmaster has acknowledged it
 *
 * Not before: the active_jobs directory is the only record of what happened,
 * and a report that never arrives has to be sendable again.
 *
 * @param job_id the job
 * @param ja_task_id the array task
 * @param pe_task_id the PE task, or nullptr
 * @param jr the job report that was acknowledged (JR_Type)
 * @return nothing
 */
void remove_acked_job_exit(u_long32 job_id, u_long32 ja_task_id, const char *pe_task_id, lListElem *jr)
{
   DENTER(TOP_LAYER);
   char *exec_file, *script_file, *tmpdir, *job_owner, *qname;
   dstring jobdir = DSTRING_INIT;
   char fname[SGE_PATH_MAX];
   char err_str_buffer[10000];
   dstring err_str;
   SGE_STRUCT_STAT statbuf;
   lListElem *jep = nullptr, *petep = nullptr, *jatep = nullptr;
   const char *pe_task_id_str; 
   const char *sge_root = bootstrap_get_sge_root();
   bool do_rm_active_dir = true;

   sge_dstring_init(&err_str, err_str_buffer, sizeof(err_str_buffer));

   if (ja_task_id == 0) {
      ERROR(MSG_SHEPHERD_REMOVEACKEDJOBEXITCALLEDWITHX_U, job_id);
      DRETURN_VOID;
   }

   pe_task_id_str = jr?lGetString(jr, JR_pe_task_id_str):nullptr;

   // check if the job shall be kept active
   {
      keep_active_t keep_active = mconf_get_keep_active();
      bool job_failed = lGetUlong(jr, JR_failed) != 0 ? true : false;

      if (keep_active == KEEP_ACTIVE_TRUE ||
          sge_getenv("SGE_KEEP_ACTIVE") ||
          (keep_active == KEEP_ACTIVE_ERROR && job_failed)) {
         do_rm_active_dir = false;
      }

      if (!do_rm_active_dir && job_failed) {
         // write failure information info a file in the active jobs dir
         write_failed_info(job_id, ja_task_id, pe_task_id, jr);
      }
   }

   /* try to find this job in our job list */
   if (execd_get_job_ja_task(job_id, ja_task_id, &jep, &jatep, false)) {
      lListElem *master_q;
      int used_slots;

      // We get here through an ACK_JOB_EXIT.
      // If it is not a pe task we are removing, then it is the master task.
      // If there are still pe tasks running, we may not yet remove the master task,
      // as we would delete the pe tasks' active_job directories and other data.
      // Just return, the ACK_JOB_EXIT will be repeated by sge_qmaster.
      if (pe_task_id == nullptr &&
          lGetNumberOfElem(lGetList(jatep, JAT_task_list)) > 0) {
         // flush the job report to speed up repeating of the ACK_JOB_EXIT
         flush_job_report(jr);
         DRETURN_VOID;
      }

      DPRINTF("REMOVING WITH jep && jatep\n");
      if (pe_task_id_str) {
         petep = lGetElemStrRW(lGetList(jatep, JAT_task_list), PET_id, pe_task_id_str);

         if (petep == nullptr) {
            ERROR(MSG_JOB_XYHASNOTASKZ_UUS, job_id, ja_task_id, pe_task_id_str);
            del_job_report(jr);
            DRETURN_VOID;
         }

         if (lGetUlong(jr, JR_state) != JEXITING) {
            WARNING(MSG_EXECD_GOTACKFORPETASKBUTISNOTINSTATEEXITING_S, pe_task_id_str);
            /* job report has to be deleted */
            del_job_report(jr);
            DRETURN_VOID;
         }

         master_q = responsible_queue(jep, jatep, petep);
      } else { 
         master_q = responsible_queue(jep, jatep, nullptr);
      }   
     
      /* use mail list of job instead of tasks one */
      if (jr != nullptr && lGetUlong(jr, JR_state) != JSLAVE) {
         reaper_sendmail(jep, jr);
      }

      /*
      ** security hook
      */
#ifdef KERBEROS
      /* destroy credentials cache of job */
      if (!pe_task_id_str)
         krb_destroy_forwarded_tgt(job_id);
#endif
      /*
      ** Execute command to delete the client's DCE or Kerberos credentials.
      */
      if (mconf_get_do_credentials()) {
         delete_credentials(sge_root, jep);
      }

      /* remove job/task active dir */
      if (do_rm_active_dir) {
         sge_get_active_job_file_path(&jobdir, job_id, ja_task_id, pe_task_id, nullptr);
         DPRINTF("removing active dir: %s\n", sge_dstring_get_string(&jobdir));
         if (sge_rmdir(sge_dstring_get_string(&jobdir), &err_str)) {
            ERROR(MSG_FILE_CANTREMOVEDIRECTORY_SS, sge_dstring_get_string(&jobdir), err_str_buffer);
         }
      }

      /* increment # of free slots. In case no slot is used any longer 
         we have to remove queues tmpdir for this job */
      /* decrement the number of used slots.
       * not done for the slave container of tightly integrated parallel jobs
       */
      used_slots = qinstance_slots_used(master_q);
      if (lGetUlong(jatep, JAT_status) == JSLAVE && pe_task_id_str == nullptr) {
         DPRINTF("remove_acked_job_exit for slave container - not decreasing used slots");
      } else {
         used_slots--;
         qinstance_set_slots_used(master_q, used_slots);
         DPRINTF("%s: used slots decreased to %d\n", lGetString(master_q, QU_full_name), used_slots);
      }

      /*
       * when the job finished / the last task of a pe job finished
       * delete the tmpdir for this job
       * the slave container of a tightly integrated parallel job 
       * does not have a tmpdir
       */
      if (used_slots == 0) {
         if (lGetUlong(jatep, JAT_status) != JSLAVE || pe_task_id_str != nullptr) {
            const char *queue_tmpdir = lGetString(master_q, QU_tmpdir);
            const char *queue_name = lGetString(master_q, QU_qname);
            // a start which failed before its TMPDIR was made has nothing to remove (CS-3290)
            if (jr != nullptr && lGetUlong(jr, JR_failed) == SSTATE_FAILURE_BEFORE_JOB &&
                !sge_tmpdir_is_present(queue_tmpdir, job_id, ja_task_id, queue_name)) {
               DPRINTF("start of job " sge_u32 "." sge_u32 " failed before its TMPDIR was made\n", job_id,
                       ja_task_id);
            } else {
               sge_remove_tmpdir(queue_tmpdir, lGetString(jep, JB_owner), lGetUlong(jep, JB_job_number),
                                 ja_task_id, queue_name);
            }
         }
      }

      if (pe_task_id_str == nullptr) {
         /*
          * Clean-up the job container (master and slave tasks)
          */

         if (!mconf_get_simulate_jobs()) {
            job_remove_spool_file(job_id, ja_task_id, nullptr, SPOOL_WITHIN_EXECD);

            if (!JOB_TYPE_IS_BINARY(lGetUlong(jep, JB_type)) &&
                lGetString(jep, JB_exec_file) &&
                lGetUlong(jatep, JAT_status) != JSLAVE) {

               /*
                * Unlink job_script if there are no other master tasks
                * (e.g. task arrays) for this job present on execd
                */
               if (count_master_tasks(*ocs::DataStore::get_master_list(SGE_TYPE_JOB), job_id) <= 1) {
                  // CS-3134: only the file qmaster named itself is removed
                  const char *exec_file = lGetString(jep, JB_exec_file);
                  if (ocs_job_exec_file_is_valid(exec_file, job_id)) {
                     DPRINTF("unlinking script file %s\n", exec_file);
                     unlink(exec_file);
                  } else {
                     const std::string job_str = std::to_string(job_id);
                     WARNING(MSG_JOB_INVALIDEXECFILE_SS, exec_file, job_str.c_str());
                  }
               }
            }
         }
      } else {
         DPRINTF("not removing job file: pe_task_id_str = %s\n", pe_task_id_str);
      }

      if (pe_task_id_str != nullptr) {
         /*
          * Clean-up the PE task (a second pass cleans the container)
          */

         /* unchain pe task element from task list */
         lRemoveElem(lGetListRW(jatep, JAT_task_list), &petep);

         /*
          * if this was the last pe_task of an exiting slave job
          * send the slave job final report
          */
         if (lGetNumberOfElem(lGetList(jatep, JAT_task_list)) == 0) {
            lListElem *jr = get_job_report(job_id, ja_task_id, nullptr);
            if (jr != nullptr && lGetUlong(jr, JR_state) == JSLAVE && ISSET(lGetUlong(jatep, JAT_state), JDELETED)) {
               add_usage(jr, "exit_status", nullptr, 0);
               flush_job_report(jr);
            }
         }
      } else {
         /* check if job has queue limits and decrease global flag if necessary */
         modify_queue_limits_flag_for_job(component_get_qualified_hostname(), jep, false);

         if (used_slots == 0 || mconf_get_simulate_jobs()) {
            /* remove the jep element only if all slave tasks are gone, we need to job object to remove the tmpdir */
            lRemoveElem(*ocs::DataStore::get_master_list_rw(SGE_TYPE_JOB), &jep);
         }
      }

      /* delete the job report */
      del_job_report(jr);

   } else {
      /* must be an ack of an ask job request from qmaster */
      DPRINTF("REMOVING WITHOUT jep && jatep\n");
      /* clean up active jobs entry */
      if (pe_task_id_str == nullptr) {
         ERROR(MSG_SHEPHERD_ACKNOWLEDGEFORUNKNOWNJOBXYZ_UUS, job_id,  ja_task_id, (pe_task_id_str ? pe_task_id_str : MSG_MASTER));

      /*
      ** security hook
      */
#ifdef KERBEROS
         krb_destroy_forwarded_tgt(job_id);
#endif
         sge_get_active_job_file_path(&jobdir, job_id, ja_task_id, pe_task_id, nullptr);
         if (SGE_STAT(sge_dstring_get_string(&jobdir), &statbuf)) {
            ERROR(MSG_SHEPHERD_CANTFINDACTIVEJOBSDIRXFORREAPINGJOBY_SU, sge_dstring_get_string(&jobdir), job_id);
         } else {
            /*** read config file written by exec_job ***/ 
            snprintf(fname, sizeof(fname), "%s/config", sge_dstring_get_string(&jobdir));
            if (read_config(fname)) {
               /* This should happen very rarely. exec_job() should avoid this 
                  condition as far as possible. One possibility for this case is, 
                  that the execd dies just after making the jobs active directory. 
                  The pain with this case is, that we have not much information
                  to report this job to qmaster. */

               if (sge_rmdir(sge_dstring_get_string(&jobdir), &err_str)) {
                  ERROR(MSG_FILE_CANTREMOVEDIRECTORY_SS, sge_dstring_get_string(&jobdir), err_str_buffer);
               }
            }

            /* do not remove xterm or qlogin starter ! */
            if ((script_file = get_conf_val("script_file")) && strcasecmp(script_file, "INTERACTIVE") && strcasecmp(script_file, "QLOGIN")) {
               if ((exec_file = get_conf_val("exec_file"))) {
                  // CS-3134: only the file qmaster named itself is removed
                  if (ocs_job_exec_file_is_valid(exec_file, job_id)) {
                     DPRINTF("removing exec_file %s\n", exec_file);
                     unlink(exec_file);
                  } else {
                     const std::string job_str = std::to_string(job_id);
                     WARNING(MSG_JOB_INVALIDEXECFILE_SS, exec_file, job_str.c_str());
                  }
               }
            }
            
            /* tmpdir */
            if ((!(tmpdir = get_conf_val("queue_tmpdir"))) || (!(qname = get_conf_val("queue"))) || (!(job_owner = get_conf_val("job_owner")))) {
               ERROR(MSG_SHEPHERD_INCORRECTCONFIGFILEFORJOBXY_UU, job_id, ja_task_id);
            } else {
               DPRINTF("removing queue_tmpdir %s\n", tmpdir);
               sge_remove_tmpdir(tmpdir, job_owner, job_id, ja_task_id, qname);
            }
         }

         /* job */
         if (!mconf_get_simulate_jobs()) {
            job_remove_spool_file(job_id, ja_task_id, nullptr, SPOOL_WITHIN_EXECD);
         }

         /* remove job/task active dir */
         if (do_rm_active_dir) {
            DPRINTF("removing active dir: %s\n", sge_dstring_get_string(&jobdir));
            if (sge_rmdir(sge_dstring_get_string(&jobdir), &err_str)) {
               ERROR(MSG_FILE_CANTREMOVEDIRECTORY_SS, sge_dstring_get_string(&jobdir), err_str_buffer);
            }
         }
      }
      del_job_report(jr);
      cleanup_job_report(job_id, ja_task_id);
   }

   sge_dstring_free(&jobdir);

   DRETURN_VOID;
}

/**************************************************************************
 This function is called if we fail to start a job. 
 Returns the appropriate job report.

 We clean up the job.
 We report the job_number and the error to the master.
 If general is set we have a general problems starting jobs.
 The master should not give us jobs in the future and the administrator
 should be informed about the problem (e.g. we cant write to a filesystem).
 **************************************************************************/
lListElem *execd_job_start_failure(
lListElem *jep,
lListElem *jatep,
lListElem *petep,
const char *error_string,
int general 
) {
   return execd_job_failure(jep, jatep, petep, error_string, general, SSTATE_FAILURE_BEFORE_JOB);
}

lListElem *execd_job_run_failure(
lListElem *jep,
lListElem *jatep,
lListElem *petep,
const char *error_string,
int general 
) {
   return execd_job_failure(jep, jatep, petep, error_string, general, SSTATE_FAILURE_AFTER_JOB);
}

static lListElem *execd_job_failure(lListElem *jep, lListElem *jatep, lListElem *petep,
                                    const char *error_string, int general, int failed)
{
   lListElem *jr;
   const lListElem *ep = nullptr;
   u_long32 jobid, jataskid = 0;
   const char *petaskid = nullptr;

   DENTER(TOP_LAYER);

   jobid = lGetUlong(jep, JB_job_number);
   if (jatep != nullptr) {
      jataskid = lGetUlong(jatep, JAT_task_number);
   }
   if (petep != nullptr) {
      petaskid = lGetString(petep, PET_id);
   }

   ERROR((failed==SSTATE_FAILURE_BEFORE_JOB)? MSG_SHEPHERD_CANTSTARTJOBXY_US: MSG_SHEPHERD_PROBLEMSAFTERSTART_DS, jobid, error_string);

   jr = get_job_report(jobid, jataskid, petaskid);
   if (jr == nullptr) {
      DPRINTF("no job report found to report job start failure!\n");
      jr = add_job_report(jobid, jataskid, petaskid, jep);
   }

   if (jr != nullptr) {
      if (petep != nullptr) {
         ep = lFirst(lGetList(petep, PET_granted_destin_identifier_list));
      } else if (jatep != nullptr) {
         ep = lFirst(lGetList(jatep, JAT_granted_destin_identifier_list));
      }

      if (ep != nullptr) {
         lSetString(jr, JR_queue_name, lGetString(ep, JG_qname));
      }

      lSetUlong(jr, JR_failed, failed);
      lSetUlong(jr, JR_general_failure, general);
      lSetString(jr, JR_err_str, error_string);

      lSetUlong(jr, JR_state, JEXITING);

      job_related_adminmail(EXECD, jr, job_is_array(jep), lGetString(jep, JB_owner),
                            ep != nullptr ? lGetUlong(ep, JG_qversion) : 0);
   }

   DRETURN(jr);
}


/**************************************************************************
 This function is called if we are asked by the master concerning a job
 we don't know anything about. We have to tell this to the qmaster, so that
 he can clean up this job.
 This is done very like the normal job finish and runs into the same
 functions in the qmaster.
 **************************************************************************/
void job_unknown(u_long32 jobid, u_long32 jataskid, char *qname)
{
   DENTER(TOP_LAYER);

   ERROR(MSG_SHEPHERD_JATASKXYISKNOWNREPORTINGITTOQMASTER, jobid, jataskid);

   // If there are still pe tasks running for this unknown job,
   // we first create the unknown reports for all the pe tasks.
   // Once they are all handled in sge_qmaster, it will repeat the ACK_SIGNAL_JOB for the master task,
   // which will then call this function again with the master task.
   // If there are no pe tasks running, we can create the job report for the master
   lListElem *job = nullptr;
   lListElem *ja_task = nullptr;
   bool unknown_tasks = false;
   if (execd_get_job_ja_task(jobid, jataskid, &job, &ja_task, false)) {
      lListElem *pe_task;
      for_each_rw(pe_task, lGetList(ja_task, JAT_task_list)) {
         // create the unknown job report for this pe task
         const char *pe_task_id = lGetString(pe_task, PET_id);
         lListElem *jr = get_job_report(jobid, jataskid, pe_task_id);
         if (jr == nullptr) {
            jr = add_job_report(jobid, jataskid, pe_task_id, nullptr);
         }
         if (jr != nullptr) {
            lSetString(jr, JR_queue_name, qname);
            lSetUlong(jr, JR_failed, ESSTATE_UNKNOWN_JOB);
            lSetUlong(jr, JR_state, JEXITING);
            lSetString(jr, JR_err_str, MSG_JR_ERRSTR_EXECDDONTKNOWJOB);
         }
         unknown_tasks = true;
      }
   }

   // If there are no pe tasks running, we create the unknown job report for the master task.
   if (!unknown_tasks) {
      lListElem *jr = get_job_report(jobid, jataskid, nullptr);
      if (jr == nullptr) {
         jr = add_job_report(jobid, jataskid, nullptr, nullptr);
      }
      if (jr != nullptr) {
         lSetString(jr, JR_queue_name, qname);
         lSetUlong(jr, JR_failed, ESSTATE_UNKNOWN_JOB);
         lSetUlong(jr, JR_state, JEXITING);
         lSetString(jr, JR_err_str, MSG_JR_ERRSTR_EXECDDONTKNOWJOB);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Triggers the cleanup of the active jobs directory and triggers sync of job states with qmaster.
 *
 * @param startup true if execd is in startup phase
 * @param shepherd_pids pids of the shepherds that have been found
 * @return true if the cleanup was successful
 */
static bool
cleanup_jobs_and_states(bool startup, const std::vector<pid_t> &shepherd_pids) {
   DENTER(TOP_LAYER);

   // check if keep_active is set.
   bool keep_active_is_set = false;
   keep_active_t keep_active = mconf_get_keep_active();
   if (keep_active == KEEP_ACTIVE_TRUE || sge_getenv("SGE_KEEP_ACTIVE") || keep_active == KEEP_ACTIVE_ERROR) {
      keep_active_is_set = true;
   }

   // process all active job directories to sync state with qmaster or remove active job directories
   DIR *cwd = opendir(ACTIVE_DIR);
   if (cwd == nullptr) {
      ERROR(MSG_FILE_CANTOPENDIRECTORYX_SS, ACTIVE_DIR, strerror(errno));
      DRETURN(false);
   }
   SGE_STRUCT_DIRENT *dent;
   while ((dent = SGE_READDIR(cwd)) != nullptr) {
      char string[256];
      const char *job_directory = dent->d_name;
      strcpy(string, job_directory);

      // skip directories "." and ".."
      if (!strcmp(job_directory, ".") || !strcmp(job_directory, "..")) {
         continue;
      }

      // parse jid and tid from directory name (<jid>.<tid>)
      u_long32 jid = 0;
      u_long32 tid = 0;
      if (const char *token = strtok(string, " ."); token != nullptr) {
         char *end;
         u_long32 tmp_id = strtol(token, &end, 10);
         if (*end == '\0') {
            jid = tmp_id;
            token = strtok(nullptr, " \n\t");
            if (token != nullptr) {
               tmp_id = strtol(token, &end, 10);
               if (*end == '\0') {
                  tid = tmp_id;
               }
            }
         }
      }

      // skip directories that are not job directories (should not happen)
      // but we have to handle this case if someone has writen garbage to the active jobs directory
      if (!jid || !tid) {
         WARNING(MSG_SHEPHERD_XISNOTAJOBDIRECTORY_S, job_directory);
         continue;
      }

      // remove active job directory for jobs that are not in the job list
      // or sync state with qmaster for jobs depending on shepherd and job state
      lListElem *jep, *ja_task = nullptr;
      bool ignore_missing_job_task = true; // missing job and task are expected. no need for error logging
      bool found_job_and_task = execd_get_job_ja_task(jid, tid, &jep, &ja_task, ignore_missing_job_task);
      if (!found_job_and_task) {

         // we have an active job directory for a job that is not in the job list
         // if keep_active is not set we remove the active job directory
         if (!keep_active_is_set) {
            if (startup) {
               ERROR(MSG_SHEPHERD_FOUNDACTIVEJOBDIRXWHILEMISSINGJOBDIRREMOVING_S, job_directory);
            }

            char path[SGE_PATH_MAX];
            snprintf(path, sizeof(path), ACTIVE_DIR"/%s", job_directory);
            sge_rmdir(path, nullptr);
            INFO("removed active jobs directory %s", path);
         }
      } else {
         // here we have a job and task that is still in the job list
         // check if shepherd is still running and handle state changes
         // by syncing state via job report with qmaster
         char dir[SGE_PATH_MAX];
         if (lGetUlong(ja_task, JAT_status) != JSLAVE) {
            snprintf(dir, sizeof(dir), "%s/%s", ACTIVE_DIR, job_directory);
            examine_job_task_from_file(startup, dir, jep, ja_task, nullptr, shepherd_pids);
         }
         lListElem *pe_task;
         for_each_rw (pe_task, lGetList(ja_task, JAT_task_list)) {
            snprintf(dir, sizeof(dir), "%s/%s/%s", ACTIVE_DIR, job_directory, lGetString(pe_task, PET_id));
            examine_job_task_from_file(startup, dir, jep, ja_task, pe_task, shepherd_pids);
         }
      }
   }

   // close directory
   closedir(cwd);
   DRETURN(true);
}


/**
 * \brief Enforces the cleanup of old jobs.
 *
 * This function can be called to enforce the expensive handling of clean_up_old_jobs()
 * This is required when
 *    - the keep active setting changes
 *    - or when state changes (delete, reschedule) are triggered during downtime of the execution daemon
 */
static bool enforce_cleanup_old_jobs = true;
void set_enforce_cleanup_old_jobs() {
   enforce_cleanup_old_jobs = true;
}

/**
 * \brief Shepherds that were already running when this execd started.
 *
 * They are not children of this process, so waitpid() in sge_reap_children_execd()
 * never sees them and their exit produces no SIGCHLD here. Nothing else notices
 * them either: the lost-SIGCHLD remedy in execd_signal_queue.cc:500 sits in the
 * signal delivery path, and a job that simply runs to its end is never signalled.
 *
 * Without a second mechanism such a job therefore stays in state "running" forever
 * once its shepherd has finished. Reproduced with "sgeexecd softstop" followed by a
 * restart -- which is the documented way to restart an execd without killing its
 * jobs, so this is a normal administrative operation, not a corner case.
 *
 * The startup reconciliation records what it found alive here, and
 * check_adopted_shepherds() polls it. That poll touches only these few processes
 * -- it does not bring back the per-minute `ps` over the host's whole process
 * table that CS-2532 removed.
 */
struct adopted_shepherd_t {
   pid_t pid;         ///< pid of the shepherd, as written to active_jobs/<job>/pid
   u_long32 job_id;   ///< the job it supervises -- part of the shepherd's process name
};
static std::vector<adopted_shepherd_t> adopted_shepherds;

/**
 * \brief Is this pid still the shepherd of that job?
 *
 * Asking it that precisely matters because pids get reused. "Does a process with
 * this pid exist" would also be answered yes by another cluster's shepherd, or by
 * any unrelated process that happened to get the number -- and a job whose
 * shepherd has long finished would never be reaped.
 *
 * On Linux the answer comes from /proc/<pid>/cmdline: its first entry is argv[0],
 * which the execd itself set to "sge_shepherd-<job_id>" before the exec
 * (exec_job.cc:2081, execlp(shepherd_path, ps_name, ...)). That ties the pid to
 * THIS job without forking anything.
 *
 * Elsewhere there is no equally cheap and portable lookup, so the weaker question
 * is asked via kill(pid, 0). That is not a regression: it is strictly more than
 * the code did before, where nothing looked at these processes at all.
 *
 * \param pid    pid to check
 * \param job_id job the pid is supposed to belong to
 * \return true if the process is still that job's shepherd
 */
static bool
adopted_shepherd_still_running(pid_t pid, u_long32 job_id) {
#if defined(LINUX)
   char path[SGE_PATH_MAX];
   snprintf(path, sizeof(path), "/proc/" pid_t_fmt "/cmdline", pid);

   FILE *fp = fopen(path, "r");
   if (fp == nullptr) {
      // Process gone -- or no /proc at all. Answering "gone" only marks the
      // reconciliation as due, and that one re-reads the process table and
      // decides. The fail-safe direction is therefore the one that checks.
      return false;
   }

   // argv is stored NUL separated, so the first entry ends at the first NUL and
   // a plain strcmp() against it compares exactly argv[0].
   char cmdline[SGE_PATH_MAX];
   size_t len = fread(cmdline, 1, sizeof(cmdline) - 1, fp);
   fclose(fp);
   cmdline[len] = '\0';

   char expected[SGE_PATH_MAX];
   snprintf(expected, sizeof(expected), "%s-" sge_u32, SGE_SHEPHERD, job_id);
   return strcmp(cmdline, expected) == 0;
#else
   // ESRCH is the only answer that means "gone"; EPERM means it exists and is
   // owned by someone else. The job is not part of the question here -- keep the
   // parameter out of the unused warnings rather than out of the signature, so
   // both branches stay callable in the same way.
   (void) job_id;
   return !(kill(pid, 0) == -1 && errno == ESRCH);
#endif
}

static void
check_adopted_shepherds() {
   DENTER(TOP_LAYER);

   if (adopted_shepherds.empty()) {
      DRETURN_VOID;
   }

   auto gone = std::remove_if(adopted_shepherds.begin(), adopted_shepherds.end(),
                              [](const adopted_shepherd_t &shepherd) {
                                 return !adopted_shepherd_still_running(shepherd.pid, shepherd.job_id);
                              });
   if (gone != adopted_shepherds.end()) {
      adopted_shepherds.erase(gone, adopted_shepherds.end());

      // Deliberately not acting on the pid itself: only mark the reconciliation
      // as due -- it re-reads the process table and decides.
      set_enforce_cleanup_old_jobs();
   }

   DRETURN_VOID;
}

/**
 * \brief Cleans up old jobs and reports them to the qmaster.
 *
 * The work itself is a reconciliation between what is on disk and what the execd has
 * in memory:
 *
 * - look for old jobs hanging around in the active jobs directory on disk
 * - to check if the shepherd is still running for jobs
 * - to identify jobs that have exited without sending a SIGCLD to the execd (e.g. due to execd downtime)
 * - to report the updated job state to the qmaster
 *
 * All this needs only to be done once during the lifetime of the execd process and should be repeated
 * in situations where set_enforce_cleanup_old_jobs() is called. There are three of them:
 *
 * - a KEEP_ACTIVE change (execd_get_new_conf.cc:100). While KEEP_ACTIVE was on, finished jobs
 *   deliberately left their active job directory behind. Switching it off makes those directories
 *   garbage that nothing else will collect, so the reconciliation has to run once more --
 *   this is a second entry point besides startup, not a variant of it.
 * - state changes (delete, reschedule) that a job went through while the execd was down.
 * - a shepherd adopted at startup has ended (check_adopted_shepherds()). Nothing else can
 *   notice that: it is not our child, so there is no SIGCHLD.
 *
 * The function is nevertheless *called* once per OLD_JOB_INTERVAL (execd_ck_to_do.cc:612)
 * and returns immediately unless a cleanup is due. That periodic call is the poll that picks up
 * such a later set_enforce_cleanup_old_jobs() and that checks the adopted shepherds, so it has to
 * stay -- but it must not be mistaken for the cleanup itself running periodically. See CS-2532.
 *
 * During startup, the function produces more output.
 *
 * \param startup Indicates if execd is in the startup phase.
 * \return true if the cleanup was successful, false otherwise.
 */
bool
clean_up_old_jobs(bool startup) {
   DENTER(TOP_LAYER);

   // Simulated jobs have no shepherd and no active job directory -- there is nothing
   // to reconcile, whether or not the cleanup is due.
   if (mconf_get_simulate_jobs()) {
      DRETURN(true);
   }

   // Run only when the cleanup is actually due: at startup, and whenever
   // set_enforce_cleanup_old_jobs() marks it due again (a KEEP_ACTIVE change, or
   // state changes that happened while the execd was down). The flag is consumed
   // here, so a due cleanup runs exactly once.
   //
   // This used to fall through to the scan whenever the job list was NOT empty
   // (CS-2532), which inverted the intent: the scan was skipped on an idle execd
   // and performed once per OLD_JOB_INTERVAL on a busy one. Each pass forks a
   // shell and a `ps` over the host's entire process table, and with several
   // execds per host they all do it, every minute, counting each other's
   // shepherds -- measured at up to 392 on a host running 34 of them.
   //
   // Scanning the process table periodically is not needed for correctness, with
   // one exception that is handled separately below. A shepherd that exits is
   // reaped through SIGCHLD via sge_reap_children_execd() (waitpid, :171), and the
   // case of a lost SIGCHLD has its own remedy: execd_signal_queue.cc:500 sets
   // sge_sig_handler_dead_children when a signal cannot be delivered while the
   // active job directory is still there. Reconciling against `ps` is a startup
   // concern -- it answers "what survived my downtime", which is a question only
   // the startup (or an enforced re-check) has.
   //
   // The exception: both of those cover shepherds that are OUR children. A
   // shepherd adopted at startup is not, and nothing signals a job that simply
   // runs to its end, so neither mechanism ever fires for it. Polling those few
   // pids restores that -- see adopted_shepherds. It is skipped during startup
   // because the list is filled by the startup reconciliation itself.
   //
   // The job list is deliberately NOT consulted: at startup it may be empty while
   // active job directories from before the restart are still on disk, and those
   // are exactly what has to be cleaned up.
   if (!startup) {
      check_adopted_shepherds();
   }

   if (!enforce_cleanup_old_jobs) {
      DRETURN(true);
   }
   enforce_cleanup_old_jobs = false;

   if (startup) {
      INFO(SFNMAX, MSG_SHEPHERD_CKECKINGFOROLDJOBS);
   } else {
      INFO(SFNMAX, MSG_SHEPHERD_CKECKINGFOROLDJOBSAFTER);
   }

   // expensive operation: find all shepherd processes via ps command
   std::vector<pid_t> shepherd_pids;
   int number_of_shepherd = sge_get_pids(shepherd_pids, SGE_SHEPHERD, PSCMD);
   if (number_of_shepherd == -1) {
      ERROR(SFNMAX, MSG_SHEPHERD_CANTGETPROCESSESFROMPSCOMMAND);
      DRETURN(false);
   }
   INFO(MSG_EXECD_FOUND_N_SHEPHERD_PROCS_I, number_of_shepherd);

   // Check for old jobs. Either remove them or report them to the qmaster depending on the state.
   cleanup_jobs_and_states(startup, shepherd_pids);

   DRETURN(true);
}

/**
 * @brief Check a job or PE task found in the active jobs directory, and report it when its shepherd is gone
 *
 * @param startup whether the daemon is starting up
 * @param dir the active jobs directory of the job or PE task
 * @param jep the job
 * @param jatep the array task
 * @param petep the PE task, or nullptr for the array task itself
 * @param pids the pids of the shepherds running on this host
 */
static void 
examine_job_task_from_file(int startup, char *dir, lListElem *jep,
                           lListElem *jatep, lListElem *petep,
                           const std::vector<pid_t> &pids)
{
   lListElem *jr = nullptr;
   bool shepherd_alive;  /* true -> this shepherd is in the process table */
   FILE *fp = nullptr;
   SGE_STRUCT_STAT statbuf;
   char fname[SGE_PATH_MAX];
   pid_t pid;           /* pid of shepherd */
   char err_str[10000];
   u_long32 jobid, jataskid;
   const char *pe_task_id_str = nullptr;
   static u_long64 startup_time = sge_get_gmt64();

   DENTER(TOP_LAYER);
   
   jobid = lGetUlong(jep, JB_job_number);
   jataskid = lGetUlong(jatep, JAT_task_number);
   if (petep != nullptr) {
      pe_task_id_str = lGetString(petep, PET_id);
   }

   if (SGE_STAT(dir, &statbuf)) {
      ERROR(MSG_SHEPHERD_CANTSTATXY_SS, dir, strerror(errno));
      DRETURN_VOID;
   }

   if (!(statbuf.st_mode & S_IFDIR)) {
      ERROR(MSG_FILE_XISNOTADIRECTORY_S, dir);
      DRETURN_VOID;
   }

   DPRINTF("Found job directory: %s\n", dir);
   if (startup) {
      INFO(MSG_SHEPHERD_FOUNDDIROFJOBX_S, dir);
   }
   
   /* Look for pid of shepherd */
   snprintf(fname, sizeof(fname), "%s/pid", dir);
   if (!(fp = fopen(fname, "r"))) {
      /* Is it 
            1. a job started before startup of execd
               In this case the job was started by the old execd 
               and there must be a pid fild -> Logging
         or is it 
            2. a newly started job
               In this case the shepherd had not enough time 
               to write the pid file -> No Logging */
      if (startup && startup_time >= lGetUlong64(jatep, JAT_start_time)) {
         DSTRING_STATIC(dstr, 100);
         ERROR(MSG_SHEPHERD_CANTREADPIDFILEXFORJOBYSTARTTIMEZX_SSSS, fname, dir, sge_ctime64(lGetUlong64(jatep, JAT_start_time), &dstr), strerror(errno));
         /* seek job report for this job - it must be contained in job report
            If this is a newly started execd we can assume the execd was broken
            in the interval between making the jobs active directory and writing
            the shepherds pid (done by the started shepherd). So we just remove
            and report this job. */
         if (!(jr=get_job_report(jobid, jataskid, pe_task_id_str))) {
            CRITICAL(MSG_SHEPHERD_MISSINGJOBXINJOBREPORTFOREXITINGJOB_U, jobid);
            jr = add_job_report(jobid, jataskid, pe_task_id_str, nullptr);
         }
         lSetUlong(jr, JR_state, JEXITING);
         /* failed before execution */
         clean_up_job(jr, ESSTATE_NO_PID, 0, job_is_array(jep), jatep, lGetString(jep, JB_owner),
                      ocs_task_registered_at_ptf(petep != nullptr ? lGetUlong(petep, PET_status)
                                                                  : lGetUlong(jatep, JAT_status)));
      }
      DRETURN_VOID;
   }
   
   if (fscanf(fp, pid_t_fmt, &pid) != 1) {
      /* most probably a newly started job
         shepherd usually just had not enough time for writing the pid file 
         if these warnings do appear frequently one might consider having
         execd (and thus the shepherds) do local spooling instead of via NFS */
      WARNING(MSG_SHEPHERD_CANTREADPIDFROMPIDFILEXFORJOBY_SS, fname, dir);
      FCLOSE_IGNORE_ERROR(fp);
      DRETURN_VOID;
   }
   FCLOSE_IGNORE_ERROR(fp);

   /* look whether shepherd is still alive */ 
   shepherd_alive = sge_contains_pid(pid, pids);

   /* report this information */
   if (shepherd_alive) {
      snprintf(err_str, sizeof(err_str), MSG_SHEPHERD_SHEPHERDFORJOBXHASPIDYANDISZALIVE_SP, dir, pid);
   } else {
      snprintf(err_str, sizeof(err_str), MSG_SHEPHERD_SHEPHERDFORJOBXHASPIDYANDISNOTALIVE_SP, dir, pid);
   }
   if (startup) {
      INFO(SFNMAX, err_str);
      modify_queue_limits_flag_for_job(component_get_qualified_hostname(), jep, true);
   } else {
      DPRINTF(err_str);
   }

   if (shepherd_alive) {     /* shepherd alive -> nothing to do */

      if (startup) {
         // A shepherd that is already running while we are still starting up cannot
         // be one of ours, so its exit will not reach us as a SIGCHLD. Remember it;
         // check_adopted_shepherds() takes it from here. Only the startup fills this
         // list -- on a later enforced run the alive shepherds are our own children.
         adopted_shepherds.push_back({pid, jobid});

         /*
            at startup we need to change the
            state of not exited jobs from JWRITTEN
            to JRUNNING
         */
         if ((jr=get_job_report(jobid, jataskid, pe_task_id_str))) {
            lSetUlong(jr, JR_state, JRUNNING);
         } else {
            /* found job in active jobs directory 
               but not in spool directory of execd */
            ERROR(MSG_SHEPHERD_INCONSISTENTDATAFORJOBX_U, jobid);
            jr = add_job_report(jobid, jataskid, pe_task_id_str, nullptr);
            lSetUlong(jr, JR_state, JEXITING);
         }
      }
      DRETURN_VOID;
   }

   /* seek job report for this job - it must be contained in job report */
   if (!(jr=get_job_report(jobid, jataskid, pe_task_id_str))) {
      CRITICAL(MSG_SHEPHERD_MISSINGJOBXYINJOBREPORT_UU, jobid, jataskid);
      jr = add_job_report(jobid, jataskid, pe_task_id_str, jep);
      DRETURN_VOID;
   }

   /* if the state is already JEXITING work is done  
      for this job and we wait for ACK from qmaster */
   if (lGetUlong(jr, JR_state)==JEXITING) {
      DPRINTF("State of job " sge_u32 "." sge_u32" already changed to JEXITING\n", jobid, jataskid);
      DRETURN_VOID;
   }

   clean_up_job(jr, 0, 0, job_is_array(jep), jatep, lGetString(jep, JB_owner),
                ocs_task_registered_at_ptf(petep != nullptr ? lGetUlong(petep, PET_status)
                                                            : lGetUlong(jatep, JAT_status)));
   reaper_finish_job_scope(jr, jep, jatep, petep);
   lSetUlong(jr, JR_state, JEXITING);
   

   flush_job_report(jr);

   DRETURN_VOID;
}

/************************************************************/
/* fill dusage with:                                        */ 
/* - data retrieved from config - file                      */
/* - data retrieved from "usage" as shepherd has written it */
/*   if we cant read "usage" exit_status = 0xffffffff       */ 
/************************************************************/
static int 
read_dusage(lListElem *jr, const char *jobdir, u_long32 jobid, u_long32 jataskid, const char *pe_task_id, int failed)
{
   char pid_file[SGE_PATH_MAX];
   FILE *fp;
   u_long32 pid;

   DENTER(TOP_LAYER);

   pid = 0xffffffff;

   snprintf(pid_file, sizeof(pid_file), "%s/pid", jobdir);

   if (failed != ESSTATE_NO_PID) {
      fp = fopen(pid_file, "r");
      if (fp != nullptr) {
         if (fscanf(fp, sge_u32 , &pid) != 1) {
            ERROR(MSG_EXECD_ERRORREADINGPIDOFJOB_UU, jobid, jataskid);
         }
         FCLOSE(fp);
      } else {
         ERROR(MSG_SHEPHERD_CANTOPENPIDFILEXFORJOBYZ_SUU, pid_file, jobid, jataskid);
      }
   }

   if (failed != ESSTATE_NO_CONFIG) {
      dstring buffer = DSTRING_INIT;
      const char *qinstance_name = nullptr;
   
      qinstance_name = sge_dstring_sprintf(&buffer, SFN "@" SFN,
                                           get_conf_val("queue"),
                                           get_conf_val("host"));
      lSetString(jr, JR_queue_name, qinstance_name);
      qinstance_name = nullptr;
      sge_dstring_free(&buffer);

      add_usage(jr, "submission_time", get_conf_val("submission_time"), (double)0);
      add_usage(jr, "priority", get_conf_val("priority"),        (double)0);
   }

   /* read "usage" file */
   /*
   ** there may be more failure states where there is no usage file
   ** but it is best if we try to read it and ignore the error if reading failed
   ** if we have an error already
   */
   if (!failed || (failed > SSTATE_BEFORE_JOB)) {
      char usage_file[SGE_PATH_MAX];
      snprintf(usage_file, sizeof(usage_file), "%s/usage", jobdir);
      fp = fopen(usage_file, "r");
      if (fp) {
         char buf[10000];
         lList *cflp = nullptr;
         u_long32 wait_status;

         read_config_list(fp, &cflp, nullptr, CF_Type, CF_name, CF_value, 0, "=", 0, buf, sizeof(buf));
         FCLOSE(fp);

         if (extract_ulong_attribute(&cflp, "wait_status", &wait_status)==0)
            lSetUlong(jr, JR_wait_status, wait_status);

         convert_attribute(&cflp, jr, "exit_status",   1);
         convert_attribute(&cflp, jr, "signal",        0);
         convert_attribute(&cflp, jr, "start_time",    0);
         convert_attribute(&cflp, jr, "end_time",      0);

         convert_attribute(&cflp, jr, "ru_wallclock",  0);

         convert_attribute(&cflp, jr, "ru_utime",      0);
         convert_attribute(&cflp, jr, "ru_stime",      0);
         convert_attribute(&cflp, jr, "ru_maxrss",     0);
         convert_attribute(&cflp, jr, "ru_ixrss",      0);
         convert_attribute(&cflp, jr, "ru_ismrss",     0);
         convert_attribute(&cflp, jr, "ru_idrss",      0);
         convert_attribute(&cflp, jr, "ru_isrss",      0);
         convert_attribute(&cflp, jr, "ru_minflt",     0);
         convert_attribute(&cflp, jr, "ru_majflt",     0);
         convert_attribute(&cflp, jr, "ru_nswap",      0);
         convert_attribute(&cflp, jr, "ru_inblock",    0);
         convert_attribute(&cflp, jr, "ru_oublock",    0);
         convert_attribute(&cflp, jr, "ru_msgsnd",     0);
         convert_attribute(&cflp, jr, "ru_msgrcv",     0);
         convert_attribute(&cflp, jr, "ru_nsignals",   0);
         convert_attribute(&cflp, jr, "ru_nvcsw",      0);
         convert_attribute(&cflp, jr, "ru_nivcsw",     0);

         build_derived_final_usage(jr, jobid, jataskid, pe_task_id);

         // report whatever is remaining in the usage list, these are custom usage values
         // written by a prolog, epilog or the job, they have to be numbers
         const lListElem *ep;
         for_each_ep(ep, cflp) {
            const char *name = lGetString(ep, CF_name);
            const char *value = lGetString(ep, CF_value);
            DEBUG("additional usage variable %s = %s", name, value);
            double number;
            if (usage_parse_number(value, number)) {
               add_usage(jr, name, nullptr, number);
            } else {
               WARNING(MSG_EXECD_CUSTOMUSAGENOTANUMBER_UUSS, jobid, jataskid, name,
                       value != nullptr ? value : "");
            }
         }
         lFreeList(&cflp);
      } else {
         ERROR(MSG_SHEPHERD_CANTOPENUSAGEFILEXFORJOBYZX_SUUS, usage_file, jobid, jataskid, strerror(errno));
         DRETURN(-1);
      }
   }


#if 0
   {
      lListElem *ep;

      if (lGetList(jr, JR_usage)) {
         DPRINTF("resulting usage attributes:\n");
      } else {
         DPRINTF("empty usage list\n");
      }   

      for_each_ep(ep, lGetList(jr, JR_usage)) {
         DPRINTF(("    \"%s\" = %f\n",
            lGetString(ep, UA_name),
            lGetDouble(ep, UA_value)));
      }
   }
#endif
   DRETURN(0);
FCLOSE_ERROR:
   ERROR(MSG_FILE_ERRORCLOSEINGXY_SS, "usage or pid", strerror(errno));
   DRETURN(-1);
}


static void build_derived_final_usage(lListElem *jr, u_long32 job_id, u_long32 ja_task_id, const char *pe_task_id)
{
   DENTER(TOP_LAYER);

   const lList *usage_list;
   double ru_cpu, pdc_cpu;
   double cpu, r_cpu,
          mem, r_mem,
          io, ioops, iow, r_io, r_ioops, r_iow, maxvmem, r_maxvmem, maxrss, r_maxrss, maxpss = 0;

   lListElem *job = nullptr;
   lListElem *ja_task = nullptr;
   const lListElem *pe_task = nullptr;

   bool accounting_summary = false;

   usage_list = lGetList(jr, JR_usage);

   bool have_mem_details = lGetElemStr(usage_list, UA_name, USAGE_ATTR_MAXPSS) != nullptr;

   /* cpu    = MAX(sum of "ru_utime" and "ru_stime" , PDC "cpu" usage) */
   ru_cpu = usage_list_get_double_usage(usage_list, "ru_utime", 0) +
            usage_list_get_double_usage(usage_list, "ru_stime", 0);
   pdc_cpu = usage_list_get_double_usage(usage_list, USAGE_ATTR_CPU, 0);
   cpu = MAX(ru_cpu, pdc_cpu);

   /* build reserved usage if required */ 
   r_cpu = r_mem = r_maxvmem = r_maxrss = 0.0;
   if (execd_get_job_ja_task(job_id, ja_task_id, &job, &ja_task, false)) {
      if (pe_task_id != nullptr) {
         pe_task = lGetSubStr(ja_task, PET_id, pe_task_id, JAT_task_list);
      }

      double wallclock;
      if (mconf_get_acct_reserved_usage() || mconf_get_sharetree_reserved_usage()) {
         // reserved usage
         u_long64 end_time = usage_list_get_ulong64_usage(usage_list, "end_time", 0);
         const lListElem *pe = lGetObject(ja_task, JAT_pe_object);
         if (pe != nullptr && lGetBool(pe, PE_accounting_summary)) {
            accounting_summary = true;
         }

         build_reserved_usage(end_time, ja_task, pe_task, &wallclock, &r_cpu, &r_mem, &r_maxvmem, &r_maxrss);
      } else {
         // non-reserved usage, need to calculate wallclock
         u_long64 start_time;
         if (pe_task == nullptr) {
            start_time = lGetUlong64(ja_task, JAT_start_time);
         } else {
            start_time = lGetUlong64(pe_task, PET_start_time);
         }
         wallclock = sge_gmt64_to_gmt32_double(sge_get_gmt64() - start_time);
      }
      add_usage(jr, USAGE_ATTR_WALLCLOCK, nullptr, wallclock);
   }

   /* mem    = PDC "mem" usage or zero */
   mem = usage_list_get_double_usage(usage_list, USAGE_ATTR_MEM, 0);

   /* io     = PDC "io" usage or zero */
   io = usage_list_get_double_usage(usage_list, USAGE_ATTR_IO, 0);
   /* ioops  = PDC "io operations" or zero */
   ioops = usage_list_get_double_usage(usage_list, USAGE_ATTR_IOOPS, 0);
   /* iow    = PDC "io wait time" or zero */
   iow = usage_list_get_double_usage(usage_list, USAGE_ATTR_IOW, 0);

   r_io = io;
   r_ioops = ioops;
   r_iow = iow;

   /* maxvmem and maxrss*/
   maxvmem = usage_list_get_double_usage(usage_list, USAGE_ATTR_MAXVMEM, 0);
   maxrss = usage_list_get_double_usage(usage_list, USAGE_ATTR_MAXRSS, 0);
   if (have_mem_details) {
      maxpss = usage_list_get_double_usage(usage_list, USAGE_ATTR_MAXPSS, 0);
   }

   DPRINTF("CPU/MEM/IO: M(%f/%f/%f) R(%f/%f/%f) acct: %s stree: %s\n", cpu, mem, io, r_cpu, r_mem, r_io,
           mconf_get_acct_reserved_usage()?"R":"M", mconf_get_sharetree_reserved_usage()?"R":"M");

   /* Report reserved usage or real usage.
    * If accounting_summary is activated for a tightly integrated
    * parallel job, we do not send any usage for the pe tasks.
    */
   if (mconf_get_acct_reserved_usage()) {
      if (!(accounting_summary && pe_task_id != nullptr)) {
         add_usage(jr, USAGE_ATTR_CPU_ACCT, nullptr, r_cpu);
         add_usage(jr, USAGE_ATTR_MEM_ACCT, nullptr, r_mem);
         add_usage(jr, USAGE_ATTR_IO_ACCT,  nullptr, r_io);
         add_usage(jr, USAGE_ATTR_IOOPS_ACCT,  nullptr, r_ioops);
         add_usage(jr, USAGE_ATTR_IOW_ACCT, nullptr, r_iow);
         if (r_maxvmem != DBL_MAX) {
            add_usage(jr, USAGE_ATTR_MAXVMEM_ACCT, nullptr, r_maxvmem);
         }
         if (r_maxrss != DBL_MAX) {
            add_usage(jr, USAGE_ATTR_MAXRSS_ACCT, nullptr, r_maxrss);
         }
      }
   } else {
      add_usage(jr, USAGE_ATTR_CPU_ACCT, nullptr, cpu);
      add_usage(jr, USAGE_ATTR_MEM_ACCT, nullptr, mem);
      add_usage(jr, USAGE_ATTR_IO_ACCT,  nullptr, io);
      add_usage(jr, USAGE_ATTR_IOOPS_ACCT,  nullptr, ioops);
      add_usage(jr, USAGE_ATTR_IOW_ACCT, nullptr, iow);
      if (maxvmem != DBL_MAX) {
         add_usage(jr, USAGE_ATTR_MAXVMEM_ACCT, nullptr, maxvmem);
      }
      if (maxrss != DBL_MAX) {
         add_usage(jr, USAGE_ATTR_MAXRSS_ACCT, nullptr, maxrss);
      }
      if (have_mem_details && maxpss != DBL_MAX) {
         add_usage(jr, USAGE_ATTR_MAXPSS_ACCT, nullptr, maxpss);
      }
   }

   /* We might have switched off sending of pe task job reports when starting the task
    * with accounting_summary & sharetree_reserved_usage - see execd_job_exec.cc. The
    * final report has to go out in any case: it is not only carrying usage, it is the
    * JEXITING notification. Without it sge_qmaster never learns that the pe task ended,
    * never acknowledges it, and the task is never removed from JAT_task_list. The
    * acknowledgement of the master task is deferred while pe tasks are left (see
    * remove_acked_job_exit() above), so the whole teardown of the job stalls - the
    * execd retries the acknowledgement once a second forever, the job stays in the
    * execd's job list, and with systemd the job slice is never stopped.
    *
    * This used to be done only when acct_reserved_usage was off, i.e. only when *real*
    * usage was wanted, which left the report suppressed for exactly the combination
    * sharetree_reserved_usage + acct_reserved_usage + accounting_summary.
    */
   if (pe_task_id != nullptr && lGetBool(jr, JR_no_send)) {
      lSetBool(jr, JR_no_send, false);
   }

   /* Report reserved usage or real usage.
    * If accounting_summary is activated for a tightly integrated
    * parallel job, we do not send any usage for the pe tasks.
    */
   if (mconf_get_sharetree_reserved_usage()) {
      if (!(accounting_summary && pe_task_id != nullptr)) {
         add_usage(jr, USAGE_ATTR_CPU, nullptr, r_cpu);
         add_usage(jr, USAGE_ATTR_MEM, nullptr, r_mem);
         add_usage(jr, USAGE_ATTR_IO,  nullptr, r_io);
         add_usage(jr, USAGE_ATTR_IOOPS,  nullptr, r_ioops);
         add_usage(jr, USAGE_ATTR_IOW, nullptr, r_iow);
         if (r_maxvmem != DBL_MAX) {
            add_usage(jr, USAGE_ATTR_MAXVMEM, nullptr, r_maxvmem);
         }
         if (r_maxrss != DBL_MAX) {
            add_usage(jr, USAGE_ATTR_MAXRSS, nullptr, r_maxrss);
         }
      }
   } else {
      // @todo What sense does this code make? We fetched the values from the jr->usage list and here write them back?
      add_usage(jr, USAGE_ATTR_CPU, nullptr, cpu);
      add_usage(jr, USAGE_ATTR_MEM, nullptr, mem);
      add_usage(jr, USAGE_ATTR_IO,  nullptr, io);
      add_usage(jr, USAGE_ATTR_IOOPS,  nullptr, ioops);
      add_usage(jr, USAGE_ATTR_IOW, nullptr, iow);
      if (maxvmem != DBL_MAX) {
         add_usage(jr, USAGE_ATTR_MAXVMEM, nullptr, maxvmem);
      }
   }

   DRETURN_VOID;
}

/*****************************************************************/
static void convert_attribute(
lList **cflpp,
lListElem *jr,
const char *name,
u_long32 udefault 
) {
   const char *s;

   s = get_conf_value(nullptr, *cflpp, CF_name, CF_value, name);
   add_usage(jr, name, s, (double)udefault);
   lDelElemStr(cflpp, CF_name, name);
}


/*****************************************************************/

static int extract_ulong_attribute(
lList **cflpp,
const char *name,
u_long32 *valuep
) {
   const char *s;
   int ret;

   if (!(s = get_conf_value(nullptr, *cflpp, CF_name, CF_value, name)))
      return -1;
   ret = sscanf(s, sge_u32, valuep);
   lDelElemStr(cflpp, CF_name, name);
   return (ret == 1)?0:-1;
}


/* send mail to users if requested */
void
reaper_sendmail(lListElem *jep, lListElem *jr) {
   const lList *mail_users; 
   u_long32 mail_options; 
   char sge_mail_subj[1024];
   char sge_mail_body[10*2048];
   char sge_mail_start[128];
   char sge_mail_end[128];
   u_long32 jobid, taskid, failed;
   double ru_utime, ru_stime, ru_wallclock;
   double ru_cpu = 0.0, ru_maxvmem = 0.0;
   int exit_status = -1, signo = -1;
   const char *q, *h, *u;
   const lListElem *ep;
   const char *pe_task_id_str;
   dstring ds;
   char buffer[128];
   dstring cpu_string = DSTRING_INIT;
   dstring maxvmem_string = DSTRING_INIT;
   const char *qualified_hostname = component_get_qualified_hostname();

   DENTER(TOP_LAYER);

   sge_dstring_init(&ds, buffer, sizeof(buffer));
   mail_users = lGetList(jep, JB_mail_list);
   mail_options = lGetUlong(jep, JB_mail_options); 
   pe_task_id_str = lGetString(jr, JR_pe_task_id_str);

   if (!(q=lGetString(jr, JR_queue_name))) {
      q = MSG_MAIL_UNKNOWN_NAME;
   }

   h = qualified_hostname;

   if (!(u=lGetString(jep, JB_owner)))
      u = MSG_MAIL_UNKNOWN_NAME;

   /* JG: TODO (397): Extend usage module: usage_list_get_ctime_usage() 
    *                 and use the other usage_list_get functions.
    */

   if ((ep=lGetSubStr(jr, UA_name, "start_time", JR_usage)))
      strcpy(sge_mail_start, sge_ctime64(lGetDouble(ep, UA_value), &ds));
   else   
      strcpy(sge_mail_start, MSG_MAIL_UNKNOWN_NAME);

   if ((ep=lGetSubStr(jr, UA_name, "end_time", JR_usage)))
      strcpy(sge_mail_end, sge_ctime64(lGetDouble(ep, UA_value), &ds));
   else   
      strcpy(sge_mail_end, MSG_MAIL_UNKNOWN_NAME);

   if ((ep=lGetSubStr(jr, UA_name, "ru_utime", JR_usage)))
      ru_utime = lGetDouble(ep, UA_value); 
   else
      ru_utime = 0;

   if ((ep=lGetSubStr(jr, UA_name, "ru_stime", JR_usage)))
      ru_stime = lGetDouble(ep, UA_value); 
   else
      ru_stime = 0;

   if ((ep=lGetSubStr(jr, UA_name, "ru_wallclock", JR_usage)))
      ru_wallclock = lGetDouble(ep, UA_value); 
   else
      ru_wallclock = 0;

   if ((ep=lGetSubStr(jr, UA_name, USAGE_ATTR_CPU_ACCT, JR_usage)))
      ru_cpu = lGetDouble(ep, UA_value);
   if ((ep=lGetSubStr(jr, UA_name, USAGE_ATTR_MAXVMEM_ACCT, JR_usage)))
      ru_maxvmem = lGetDouble(ep, UA_value);

   jobid = lGetUlong(jr, JR_job_number);
   taskid = lGetUlong(jr, JR_ja_task_number);

   failed = lGetUlong(jr, JR_failed);
   
   if ((ep=lGetSubStr(jr, UA_name, "exit_status", JR_usage)))
      exit_status = (int)lGetDouble(ep, UA_value);
   
   double_print_time_to_dstring(ru_cpu, &cpu_string, true);
   double_print_memory_to_dstring(ru_maxvmem, &maxvmem_string);

	/* send job exit mail only for master task */ 
   if ((VALID(MAIL_AT_EXIT, mail_options)) && !failed && !pe_task_id_str) {
      dstring utime_string = DSTRING_INIT;
      dstring stime_string = DSTRING_INIT;
      dstring wtime_string = DSTRING_INIT;

      DPRINTF("mail VALID at EXIT\n");
      double_print_time_to_dstring(ru_utime, &utime_string, true);
      double_print_time_to_dstring(ru_stime, &stime_string, true);
      double_print_time_to_dstring(ru_wallclock, &wtime_string, true);
      if (job_is_array(jep)) {
         snprintf(sge_mail_subj, sizeof(sge_mail_subj), MSG_MAIL_SUBJECT_JA_TASK_COMP_UUS,
                  jobid, taskid, lGetString(jep, JB_job_name));
         snprintf(sge_mail_body, sizeof(sge_mail_body), MSG_MAIL_BODY_COMP_SSSSSSSSSSSI, sge_mail_subj, u, q, h,
                 sge_mail_start, sge_mail_end, sge_dstring_get_string(&utime_string),
                 sge_dstring_get_string(&stime_string), sge_dstring_get_string(&wtime_string),
                 (ru_cpu     == 0.0) ? "NA":sge_dstring_get_string(&cpu_string),
                 (ru_maxvmem == 0.0) ? "NA":sge_dstring_get_string(&maxvmem_string),
                 exit_status);
      } else {
         snprintf(sge_mail_subj, sizeof(sge_mail_subj), MSG_MAIL_SUBJECT_JOB_COMP_US,
                  jobid, lGetString(jep, JB_job_name));
         snprintf(sge_mail_body, sizeof(sge_mail_body), MSG_MAIL_BODY_COMP_SSSSSSSSSSSI, sge_mail_subj, u, q, h,
                  sge_mail_start, sge_mail_end, sge_dstring_get_string(&utime_string),
                  sge_dstring_get_string(&stime_string), sge_dstring_get_string(&wtime_string),
                  (ru_cpu     == 0.0) ? "NA":sge_dstring_get_string(&cpu_string),
                  (ru_maxvmem == 0.0) ? "NA":sge_dstring_get_string(&maxvmem_string),
                  exit_status);
      }

      cull_mail(EXECD, mail_users, sge_mail_subj, sge_mail_body, MSG_MAIL_TYPE_COMP);
      sge_dstring_free(&utime_string);
      sge_dstring_free(&stime_string);
      sge_dstring_free(&wtime_string);
   }

   if (((VALID(MAIL_AT_ABORT, mail_options)) 
       || (VALID(MAIL_AT_EXIT, mail_options))) && 
       (failed || lGetUlong(jr, JR_general_failure)==GFSTATE_JOB)) {
      char exitstr[256];
      const char *err_str;
      const char *action, *comment = "";

      if (failed==SSTATE_MIGRATE) {
         action = MSG_MAIL_ACTION_MIGR;
      } else if (failed==SSTATE_AGAIN) {
         action = MSG_MAIL_ACTION_RESCH;
      } else if (failed==SSTATE_APPERROR) {
         action = MSG_MAIL_ACTION_APPERROR;
      } else if (lGetUlong(jr, JR_general_failure)==GFSTATE_JOB) {
         action = MSG_MAIL_ACTION_ERR;
         comment = MSG_MAIL_ACTION_ERR_COMMENT;
      } else {
         action = MSG_MAIL_ACTION_ABORT;
      }

      if ((ep=lGetSubStr(jr, UA_name, "signal", JR_usage)))
         signo = (u_long32)lGetDouble(ep, UA_value);

      if (!(err_str=lGetString(jr, JR_err_str)))
         err_str = MSG_UNKNOWNREASON;

      DPRINTF("MAIL VALID at ABORT\n");
      snprintf(exitstr, sizeof(exitstr), "%d", exit_status);
      if (pe_task_id_str == nullptr) {
         if (job_is_array(jep)) {
            snprintf(sge_mail_subj, sizeof(sge_mail_subj), MSG_MAIL_SUBJECT_JA_TASK_STATE_UUSS, jobid,
                     taskid, lGetString(jep, JB_job_name), action);
            snprintf(sge_mail_body, sizeof(sge_mail_body), MSG_MAIL_BODY_STATE_SSSSSSSSSSSSS, sge_mail_subj, exitstr,
                     sge_sig2str(signo), u, q, h, sge_mail_start, sge_mail_end,
                     (ru_cpu     == 0.0) ? "NA":sge_dstring_get_string(&cpu_string),
                     (ru_maxvmem == 0.0) ? "NA":sge_dstring_get_string(&maxvmem_string),
                     get_sstate_description(failed), err_str, comment);
         } else {
            snprintf(sge_mail_subj, sizeof(sge_mail_subj), MSG_MAIL_SUBJECT_JOB_STATE_USS,
                     jobid, lGetString(jep, JB_job_name), action);
            snprintf(sge_mail_body, sizeof(sge_mail_body), MSG_MAIL_BODY_STATE_SSSSSSSSSSSSS, sge_mail_subj, exitstr,
                     sge_sig2str(signo), u, q, h, sge_mail_start, sge_mail_end,
                     (ru_cpu     == 0.0) ? "NA":sge_dstring_get_string(&cpu_string),
                     (ru_maxvmem == 0.0) ? "NA":sge_dstring_get_string(&maxvmem_string),
                     get_sstate_description(failed), err_str, comment);
         }
         cull_mail(EXECD, mail_users, sge_mail_subj, sge_mail_body, MSG_MAIL_TYPE_STATE);
      }
   }

   sge_dstring_free(&cpu_string);
   sge_dstring_free(&maxvmem_string);
   DRETURN();
}

/****** reaper_execd/execd_slave_job_exit() ************************************
*  NAME
*     execd_slave_job_exit() -- make pe slave job report exit
*
*  SYNOPSIS
*     void execd_slave_job_exit(u_long32 job_id, u_long32 ja_task_id) 
*
*  FUNCTION
*     When the master task of a tightly integrated pe job exited,
*     qmaster sends a request to all slave execds to report 
*     the exit of the slave job container once all pe tasks
*     have finished.
*     This function sets the slave job to status JEXITING,
*     if all pe tasks already exited, it triggers sending
*     of the final slave job report.
*     The ACK_SIGNAL_SLAVE is repeated by sge_qmaster until all
*     slave tasks have finished and sge_execd sent the final
*     report for this job.
*
*  INPUTS
*     u_long32 job_id     - job id of the slave job
*     u_long32 ja_task_id - ja_task id of the slave job
*
*  NOTES
*     MT-NOTE: execd_slave_job_exit() is MT safe 
*******************************************************************************/
void execd_slave_job_exit(u_long32 job_id, u_long32 ja_task_id)
{
   lListElem *job = nullptr;
   lListElem *ja_task = nullptr;

   if (execd_get_job_ja_task(job_id, ja_task_id, &job, &ja_task, false)) {
      /* kill possibly still running tasks */
      signal_job(job_id, ja_task_id, SGE_SIGKILL);

      /* if there are no pe_tasks running
       * we can finish the slave job right away
       */
      if (lGetNumberOfElem(lGetList(ja_task, JAT_task_list)) == 0) {
         lListElem *jr = get_job_report(job_id, ja_task_id, nullptr);

         // qmaster only has to see *an* exit status here to know that this host is
         // done with the job - the value itself carries no information for a slave
         // container, whose job report has none of its own.
         //
         // The master host gets this request as well: ack_all_slaves() walks the
         // whole gdil and the master host is one of its entries. There the report is
         // the master task's own and already carries the status the job ended with,
         // so overwriting it would replace it with a zero and make the accounting
         // record of a failed job indistinguishable from a successful one (CS-2632).
         if (jr != nullptr && lGetSubStr(jr, UA_name, "exit_status", JR_usage) == nullptr) {
            add_usage(jr, "exit_status", nullptr, 0);
         }
         flush_job_report(jr);
      }
   }
}

/****** reaper_execd/clean_up_binding() ****************************************
*  NAME
*     clean_up_binding() -- Releases the resources used by a job for core binding. 
*
*  SYNOPSIS
*     static void clean_up_binding(char* binding) 
*
*  FUNCTION
*     Checks which cores the job was bound to and releases them (i.e. 
*     the as used marked cores where marked as free so that other jobs 
*     can be bound to any of these cores). 
*
*  INPUTS
*     char* binding - Pointer to the "binding" line out of the config file. 
*
*  RESULT
*     static void - void
*
*
*  NOTES
*     MT-NOTE: clean_up_binding() is not MT safe 
*
*  SEE ALSO
*     ???/???
*******************************************************************************/
static void clean_up_binding(char* binding)
{
   DENTER(TOP_LAYER);

   if (binding == nullptr || strcasecmp("nullptr", binding) == 0
      || strcasecmp("no_job_binding", binding) == 0) {
      /* no binding was instructed */
      DRETURN_VOID;
   }
   
#if defined(BINDING_SOLARIS)
   if (strstr(binding, "psrset:") != nullptr) {
      /* we are on Solaris and a processor set was created -> deaccount it and delete it */
      int processor_set_id = -1;

      /* check if just the enviroment variable SGE_BINDING was set 
         or the pe_hostfile was written */
      if ((strstr(binding,"env_") != nullptr) || (strstr(binding,"pe_") != nullptr)) {

         char* topo;
         /* no processor set was created */
         DPRINTF("Environment variable or pe_hostfile was set for binding");
         /* do not delete processor set (because it was not created) 
            but free resources */
         if ((sge_strtok(binding, ":") != nullptr)
             && (sge_strtok(nullptr, ":") != nullptr)
             && (topo = sge_strtok(nullptr, ":")) != nullptr) {
            
             /* update the string which represents the currently used cores 
                on execution daemon host */
             free_topology(topo, -1);
         }

      } else if (sge_strtok(binding, ":") != nullptr) {
         /* parse the psrset number right after "psrset:" */
         /* parse the rest of the line */
         char* pset_id;
         /* topology used by job */ 
         char* topo; 

         if ((pset_id = sge_strtok(nullptr, ":")) != nullptr) {
            /* finally get the processor set id */
            processor_set_id = atoi(pset_id);
            /* check if a processor set was created (is not the case 
               when the job was using ALL available cores -> no 
               processor set can be created because it is not allowed 
               from OS) */
            if (processor_set_id != -1) {

               /* must be root in order to delete processor set */
               sge_switch2start_user();
            
               if (pset_destroy((psetid_t)processor_set_id) != 0) {
                  /* couldn't delete pset */
                  INFO("Couldn't delete processor set");
               }

               sge_switch2admin_user();

               /* release the resources used by the job */
               if ((topo = sge_strtok(nullptr, ":")) != nullptr) {
                  /* update the string which represents the currently used cores 
                     on execution daemon host */
                  free_topology(topo, -1);
               } else {
                  WARNING("No resource string found in config entry binding");
               }
            } else {
               /* processor set id was -1 -> we don't have to delete it */
               DPRINTF("No processor set was generated for this job!");
            }
         }
      }

   }
#endif

#if defined(OCS_HWLOC)
   /* on Linux the used topology can be found just after the last ":" */
   /* -> find the used topology and release it */
   
   if (strstr(binding, ":") != nullptr) {
      /* there was an order from execd to shepherd for binding */
      /* seach the string after the last ":" -> this 
         is the topology used by the job */
      char* topo = nullptr;
      topo = strrchr(binding, ':');
      free_topology(++topo, -1);
      INFO("topology used by job freed");
   } else {
      /* couldn't find valid topology string in config file */
      WARNING("No resource string found in config entry binding");
   }

#endif

   DRETURN_VOID;
}

/****** reaper_execd/count_master_tasks() ****************************************
*  NAME
*     count_master_tasks() -- Counts the number of master tasks present for a job
*
*  SYNOPSIS
*     int count_master_tasks(const lList *lp, u_long32 job_id)
*
*  FUNCTION
*     Counts the number of master tasks for a specific job that are present
*     on the execd.
*
*  INPUTS
*     const lList *lp - Pointer to the job list
*     u_long32 job_id - Job number to count master tasks for
*
*  RESULT
*     int             - Number of master tasks found
*
*  NOTES
*     MT-NOTE: count_master_tasks() is MT safe
*******************************************************************************/
int count_master_tasks(const lList *lp, u_long32 job_id)
{
   const void *iterator = nullptr;
   int master_jobs = 0;
   const lListElem *jep;

   DENTER(TOP_LAYER);

   jep = lGetElemUlongFirst(lp, JB_job_number, job_id, &iterator);
   while (jep != nullptr) {
      const lListElem *jatep = lFirst(lGetList(jep, JB_ja_tasks));
      while (jatep != nullptr) {
         if (lGetUlong(jatep, JAT_status) != JSLAVE) {
            master_jobs++;
         }
         jatep = lNext(jatep);
      }
      jep = lGetElemUlongNext(lp, JB_job_number, job_id, &iterator);
   }

   DPRINTF("Found %d master jobs for " sge_u32, master_jobs, job_id);

   DRETURN(master_jobs);
}

void simulated_job_exit(const lListElem *jep, lListElem *jatep, u_long32 sig) {
   DENTER(TOP_LAYER);

   u_long32 jobid = lGetUlong(jep, JB_job_number);
   u_long32 jataskid = lGetUlong(jatep, JAT_task_number);

   u_long32 state = lGetUlong(jatep, JAT_status);
   if (state == JEXITING) {
      DPRINTF("Simulated job " sge_u32"." sge_u32" is already in state JEXITING\n", jobid, jataskid);
   } else {
      DPRINTF("Simulated job " sge_u32"." sge_u32" is %s\n", jobid, jataskid, sig == 0 ? "exiting" : "killed");

      lListElem *jr = get_job_report(jobid, jataskid, nullptr);
      if (jr == nullptr) {
         ERROR(MSG_JOB_MISSINGJOBXYINJOBREPORTFOREXITINGJOBADDINGIT_UU, jobid, jataskid);
         jr = add_job_report(jobid, jataskid, nullptr, jep);
      }

      lSetUlong(jr, JR_state, JEXITING);
      add_usage(jr, "submission_time", nullptr, lGetUlong64(jep, JB_submission_time));

      u_long64 start_time = lGetUlong64(jatep, JAT_start_time);
      add_usage(jr, "start_time", nullptr, start_time);

      // get the current time as end time - it shall contain overhead in sge_execd
      u_long64 end_time = sge_get_gmt64();
      lSetUlong64(jatep, JAT_end_time, end_time);
      add_usage(jr, "end_time", nullptr, end_time);

      double wallclock = sge_gmt64_to_gmt32_double(end_time - start_time);
      add_usage(jr, "ru_wallclock", nullptr, wallclock);
      add_usage(jr, USAGE_ATTR_CPU_ACCT, nullptr, wallclock * 0.5);
      add_usage(jr, "ru_utime", nullptr, wallclock * 0.4);
      add_usage(jr, "ru_stime", nullptr, wallclock * 0.1);

      if (sig > 0) {
         add_usage(jr, "exit_status", nullptr, 137);
         add_usage(jr, "signal", nullptr, sig);
      } else {
         add_usage(jr, "exit_status", nullptr, 0);
      }

      lSetUlong(jatep, JAT_status, JEXITING);
      flush_job_report(jr);
   }


   DRETURN_VOID;
}
