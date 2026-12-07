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
 * @brief qevent - an event client that prints the cluster event stream, for testing and diagnosis
 */

#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <sys/types.h>

#if 0
#define QEVENT_SHOW_ALL
#endif

#if defined(FREEBSD) || defined(NETBSD) || defined(DARWIN)
#include <sys/time.h>
#endif

#include <sys/resource.h>
#include <sys/wait.h>

#include "uti/ocs_TerminationManager.h"
#include "uti/sge_log.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/tom/ocs_tom_ET.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Select.h"

#include "mir/sge_mirror.h"
#include "mir/msg_mirlib.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "comm/cl_commlib.h"

#include "ocs_qevent.h"
#include "sig_handlers.h"
#include "msg_clients_common.h"

u_long Global_jobs_running = 0;      ///< jobs seen started but not yet finished, printed by the `-ts` mode
u_long Global_jobs_registered = 0;   ///< jobs seen submitted, printed by the `-ts` mode

/** @brief The parsed command line
 *
 * A global because the event callbacks take a fixed signature and still have to
 * reach the trigger scripts the user asked for.
 */
qevent_options *Global_qevent_options;


static void qevent_show_usage();
static void qevent_testsuite_mode(sge_evc_class_t *&evc);
static void qevent_subscribe_mode(sge_evc_class_t *&evc);
static void qevent_monitor_all_mode(sge_evc_class_t *&evc);
static void ocs_qevent_check_subscribe(sge_mirror_error ret, sge_evc_class_t *&evc);
static const char* qevent_get_event_name(int event);
static void ocs_qevent_mirror_shutdown(sge_evc_class_t *&evc);
static void qevent_trigger_scripts(int qevent_event, qevent_options *option_struct,
                                   ocs::tom::ConstElement<ocs::tom::ET> event);
static void qevent_start_trigger_script(int qevent_event, const char* script_file,
                                        ocs::tom::ConstElement<ocs::tom::ET> event);
static qevent_options* qevent_get_option_struct();
static void qevent_set_option_struct(qevent_options *option_struct);


static void  qevent_set_option_struct(qevent_options *option_struct) {
   Global_qevent_options=option_struct;
}


static qevent_options* qevent_get_option_struct() {
   return Global_qevent_options;
}

static void qevent_dump_pid_file() {
   sge_write_pid("qevent.pid");
}

/**
 * @brief Mirror callback printing every event it is handed
 *
 * @param evc the event client, unused
 * @param type the object type of the event
 * @param action the action of the event, unused
 * @param event the event (ET)
 * @param clientdata the callback's client data, unused
 * @return always SGE_EMA_OK
 */
static sge_callback_result
print_event([[maybe_unused]] sge_evc_class_t *evc, [[maybe_unused]] const sge_object_type type,
            [[maybe_unused]] const sge_event_action action, const ocs::tom::ConstElement<ocs::tom::ET> event,
            [[maybe_unused]] void *clientdata) {
   DENTER(TOP_LAYER);

   char buffer[1024];
   dstring buffer_wrapper;

   sge_dstring_init(&buffer_wrapper, buffer, sizeof(buffer));

   fprintf(stdout, "%s\n", event_text(event, &buffer_wrapper));
   fflush(stdout);

   DRETURN(SGE_EMA_OK);
}

#ifndef QEVENT_SHOW_ALL

/**
 * @brief The status of an array task in the mirrored job list
 *
 * @param job_id the job
 * @param ja_task_id the array task
 *
 * @return the status of the task, JIDLE if the mirror does not hold it
 */
static u_long
get_current_jatask_status(const u_long job_id, const u_long ja_task_id) {
   DENTER(TOP_LAYER);
   uint32_t ret = JIDLE;
   // the mirror keeps the job master list with JB, so it is wrapped unchecked
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   if (const auto job = master_job_list.find_first<JB_job_number>(job_id)) {
      if (const auto ja_task = job.find_first_in<JB_ja_tasks, JAT_task_number>(ja_task_id)) {
         ret = ja_task.get<JAT_status>();
      }
   }
   DRETURN(ret);
}

/**
 * @brief Mirror callback of the testsuite mode: print job start, finish, add and delete
 *
 * @param evc the event client
 * @param type the object type of the event
 * @param action the mirror action
 * @param et the event (ET)
 * @param client_data unused
 *
 * @return SGE_EMA_OK
 */
static sge_callback_result
print_jatask_event([[maybe_unused]] sge_evc_class_t *evc, [[maybe_unused]] const sge_object_type type,
                   [[maybe_unused]] const sge_event_action action, const ocs::tom::ConstElement<ocs::tom::ET> et,
                   [[maybe_unused]] void *client_data) {
   DENTER(TOP_LAYER);

   char buffer[1024];
   dstring buffer_wrapper;

   sge_dstring_init(&buffer_wrapper, buffer, sizeof(buffer));

   DPRINTF("%s\n", event_text(et, &buffer_wrapper));
   if (et.has<ET_type>()) {
      uint32_t event_type = et.get<ET_type>();
      uint64_t timestamp = et.get<ET_timestamp>();

      if (event_type == sgeE_JATASK_MOD) {
         // ET_new_version carries the objects of the event's type, JAT for a task event
         const auto jat = et.get_as<ET_new_version, ocs::tom::JAT>();
         u_long job_id  = et.get<ET_intkey>();
         u_long task_id = et.get<ET_intkey2>();
         // we might get a JATASK_MOD event for a task that is already in transfer or running == already counted
         // then ignore the event
         uint32_t current_status = get_current_jatask_status(job_id, task_id);
         if (current_status != JRUNNING && current_status != JTRANSFERING) {
            const auto ep = jat.front();
            u_long job_status = ep.get<JAT_status>();
            int task_running = (job_status==JRUNNING || job_status==JTRANSFERING);

            if (task_running) {
               fprintf(stdout,"JOB_START (%ld.%ld:ECL_TIME=" sge_u64 ")\n", job_id ,task_id, timestamp);
               Global_jobs_running++;
            }
         }
      }
      if (event_type == sgeE_JOB_FINISH) {
         u_long job_id = et.get<ET_intkey>();
         u_long task_id = et.get<ET_intkey2>();
         fprintf(stdout,"JOB_FINISH (%ld.%ld:ECL_TIME=" sge_u64 ")\n", job_id, task_id, timestamp);
         Global_jobs_running--;
      }
      if (event_type == sgeE_JOB_ADD) {
         // ET_new_version carries the objects of the event's type, JB for a job event
         const auto jobs = et.get_as<ET_new_version, ocs::tom::JB>();
         u_long job_id  = et.get<ET_intkey>();
         u_long task_id = et.get<ET_intkey2>();
         const auto ep = jobs.front();
         const char* job_project = ep.get<JB_project>();
         if (job_project == nullptr) {
            job_project = "NONE";
         }
         fprintf(stdout,"JOB_ADD (%ld.%ld:ECL_TIME=" sge_u64 ":project=%s)\n", job_id, task_id, timestamp,job_project);
         Global_jobs_registered++;
      }
      if (event_type == sgeE_JOB_DEL) {
         u_long job_id  = et.get<ET_intkey>();
         u_long task_id = et.get<ET_intkey2>();
         fprintf(stdout,"JOB_DEL (%ld.%ld:ECL_TIME=" sge_u64 ")\n", job_id, task_id, timestamp);
         Global_jobs_registered--;
      }
   }
   DRETURN(SGE_EMA_OK);
}
#endif

/**
 * @brief Mirror callback of the trigger mode: start the trigger scripts of a job or task end
 *
 * @param evc the event client
 * @param type the object type of the event
 * @param action the mirror action
 * @param et the event (ET)
 * @param client_data unused
 *
 * @return SGE_EMA_OK
 */
static sge_callback_result
analyze_jatask_event([[maybe_unused]] sge_evc_class_t *evc, [[maybe_unused]] const sge_object_type type,
                     [[maybe_unused]] const sge_event_action action, const ocs::tom::ConstElement<ocs::tom::ET> et,
                     [[maybe_unused]] void *client_data) {
   DENTER(TOP_LAYER);

   char buffer[1024];
   dstring buffer_wrapper;

   sge_dstring_init(&buffer_wrapper, buffer, sizeof(buffer));

   if (et.has<ET_type>()) {
      uint32_t event_type = et.get<ET_type>();

      if (event_type == sgeE_JATASK_MOD) {
         // ET_new_version carries the objects of the event's type, JAT for a task event
         const auto jat = et.get_as<ET_new_version, ocs::tom::JAT>();
         const auto ep = jat.front();
         u_long job_status = ep.get<JAT_status>();
         int task_running = (job_status==JRUNNING || job_status==JTRANSFERING);
         if (task_running) {
         }
      }

      if (event_type == sgeE_JOB_ADD) {
         /* const auto jat = ocs::tom::get<ET_new_version>(event);
         uint32_t job_id  = ocs::tom::get<ET_intkey>(event);
         uint32_t task_id = ocs::tom::get<ET_intkey2>(event);
         const auto ep = ocs::tom::ConstRawList(jat).front(); */
      }

      if (event_type == sgeE_JOB_DEL) {
         qevent_trigger_scripts(QEVENT_JB_END, qevent_get_option_struct(), et);
      }

      if (event_type == sgeE_JATASK_DEL) {
         qevent_trigger_scripts(QEVENT_JB_TASK_END, qevent_get_option_struct(), et);
      }


   }

   DRETURN(SGE_EMA_OK);
}


/**
 * @brief Start the trigger scripts registered for an event
 *
 * @param qevent_event the qevent event (QEVENT_JB_END, QEVENT_JB_TASK_END)
 * @param option_struct the options holding the registered scripts
 * @param event the event (ET)
 */
static void qevent_trigger_scripts(const int qevent_event, qevent_options *option_struct,
                                   const ocs::tom::ConstElement<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);

   if (option_struct->trigger_option_count > 0) {
      INFO("trigger for event " SFN "\n", qevent_get_event_name(qevent_event) );
      for (int i = 0; i < option_struct->trigger_option_count; i++) {
         if ( (option_struct->trigger_option_events)[i] == qevent_event ) {
            qevent_start_trigger_script(qevent_event ,(option_struct->trigger_option_scripts)[i], event);
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Start one trigger script for an event, with the event name, job id and task id as arguments
 *
 * @param qevent_event the qevent event
 * @param script_file the script
 * @param event the event (ET)
 */
static void qevent_start_trigger_script(const int qevent_event, const char* script_file,
                                        const ocs::tom::ConstElement<ocs::tom::ET> event) {
   DENTER(TOP_LAYER);

   uint32_t jobid, taskid;
   const char* event_name;
   int pid;
   char buffer[MAX_STRING_SIZE];
   char buffer2[MAX_STRING_SIZE];

   jobid  = event.get<ET_intkey>();
   taskid = event.get<ET_intkey2>();
   event_name = qevent_get_event_name(qevent_event);


   /* test if script is executable and valid file */
   if (!sge_is_file(script_file)) {
      ERROR("no script file: " SFQ, script_file);
      DRETURN_VOID;
   }

   /* is file executable ? */
   if (!sge_is_executable(script_file)) {
      ERROR("file not executable: " SFQ, script_file);
      DRETURN_VOID;
   }

   pid = fork();
   if (pid < 0) {
      ERROR("fork() error");
      DRETURN_VOID;
   }

   if (pid > 0) {
      int exit_status;
         struct rusage rusage{};
         int status;
         wait3(&status, 0, &rusage);
         exit_status = status;

      if ( WEXITSTATUS(exit_status) == 0 ) {
         INFO("exit status of script: %d\n", WEXITSTATUS(exit_status));
      } else {
         ERROR("exit status of script: %d\n", WEXITSTATUS(exit_status));
      }
      DRETURN_VOID;
   } else {
      const char *basename = sge_basename( script_file, '/' );
      /*      SETPGRP;  */
      /*      sge_close_all_fds(nullptr); */
      snprintf(buffer, sizeof(buffer), sge_u32, jobid);
      snprintf(buffer2, sizeof(buffer2), sge_u32, taskid);
      execlp(script_file, basename, event_name, buffer, buffer2, (char *) nullptr);
   }
   exit(1);
}

static void qevent_show_usage() {
   dstring ds;
   char buffer[256];

   sge_dstring_init(&ds, buffer, sizeof(buffer));

   fprintf(stdout, "%s\n", feature_get_product_name(FS_SHORT_VERSION, &ds));
   fprintf(stdout, "%s\n", MSG_SRC_USAGE );

   fprintf(stdout,"qevent [-h|-help] -ts|-testsuite\n");
   fprintf(stdout,"qevent [-h|-help] -sm|-subscribe\n");
   fprintf(stdout,"qevent [-h|-help] -am|-all\n");
   fprintf(stdout,"qevent [-h|-help] -trigger EVENT SCRIPT [ -trigger EVENT SCRIPT, ... ]\n\n");

   fprintf(stdout,"   -h,  -help             show usage\n");
   fprintf(stdout,"   -ts, -testsuite        run in testsuite mode\n");
   fprintf(stdout,"   -sm, -subscribe        run in subscribe mode\n");
   fprintf(stdout,"   -am, -all              subscribe to and print all events\n");
   fprintf(stdout,"   -trigger EVENT SCRIPT  start SCRIPT (executable) when EVENT occurs\n");
   fprintf(stdout,"\n");
   fprintf(stdout,"SCRIPT - path to a executable shell script\n");
   fprintf(stdout,"         1. command line argument: event name\n");
   fprintf(stdout,"         2. command line argument: jobid\n");
   fprintf(stdout,"         3. command line argument: taskid\n");
   fprintf(stdout,"EVENT  - One of the following event category:\n");
   fprintf(stdout,"         %s      - job end event\n", qevent_get_event_name(QEVENT_JB_END));
   fprintf(stdout,"         %s - job task end event\n", qevent_get_event_name(QEVENT_JB_TASK_END));
}


static void qevent_parse_command_line([[maybe_unused]] int argc, char **argv, qevent_options *option_struct) {
   DENTER(TOP_LAYER);


   option_struct->help_option = 0;
   option_struct->testsuite_option = 0;
   option_struct->subscribe_option = 0;
   option_struct->monitor_all_option = 0;
   option_struct->trigger_option_count =0;

   while (*(++argv)) {
      if (!strcmp("-h", *argv) || !strcmp("-help", *argv)) {
         option_struct->help_option = 1;
         continue;
      }
      if (!strcmp("-ts", *argv) || !strcmp("-testsuite", *argv)) {
         option_struct->testsuite_option = 1;
         continue;
      }
      if (!strcmp("-sm", *argv) || !strcmp("-subscribe", *argv)) {
         option_struct->subscribe_option = 1;
         continue;
      }
      if (!strcmp("-am", *argv) || !strcmp("-all", *argv)) {
         option_struct->monitor_all_option = 1;
         continue;
      }
      if (!strcmp("-trigger", *argv)) {
         int ok = 0;
         if (option_struct->trigger_option_count >= MAX_TRIGGER_SCRIPTS ) {
            sge_dstring_sprintf(option_struct->error_message,
                                "option \"-trigger\": only %d trigger arguments supported\n",
                                MAX_TRIGGER_SCRIPTS);
            break;
         }

         ++argv;
         if (*argv) {
            /* get EVENT argument */
            if (strcmp(qevent_get_event_name(QEVENT_JB_END),*argv) == 0) {
               ok = 1;
               (option_struct->trigger_option_events)[option_struct->trigger_option_count] = QEVENT_JB_END;
            }
            if (strcmp(qevent_get_event_name(QEVENT_JB_TASK_END),*argv) == 0) {
               ok = 1;
               (option_struct->trigger_option_events)[option_struct->trigger_option_count] = QEVENT_JB_TASK_END;
            }

            if (!ok) {
               sge_dstring_append(option_struct->error_message,"option \"-trigger\": undefined EVENT type\n");
               break;
            }
         } else {
            sge_dstring_append(option_struct->error_message,"option \"-trigger\": found no EVENT argument\n");
            break;
         }
         ++argv;
         if (*argv) {
            /* get SCRIPT argument */

            /* check for SCRIPT file */
            if (!sge_is_file(*argv)) {
               sge_dstring_sprintf(option_struct->error_message,
                                   "option \"-trigger\": SCRIPT file %s not found\n",
                                   (*argv));
               break;
            }

            /* is file executable ? */
            if (!sge_is_executable(*argv)) {
               sge_dstring_sprintf(option_struct->error_message,
                                   "option \"-trigger\": SCRIPT file %s not executable\n",
                                   (*argv));
               break;

            }

            (option_struct->trigger_option_scripts)[option_struct->trigger_option_count] = *argv;
            (option_struct->trigger_option_count)++;
         } else {
            sge_dstring_append(option_struct->error_message,"option \"-trigger\": found no SCRIPT argument\n");
            break;
         }
         continue;
      }


      /* unknown option */
      if ( *argv[0] == '-' ) {
         sge_dstring_append(option_struct->error_message,"unknown option: ");
         sge_dstring_append(option_struct->error_message,*argv);
         sge_dstring_append(option_struct->error_message,"\n");
      } else {
         sge_dstring_append(option_struct->error_message,"unknown argument: ");
         sge_dstring_append(option_struct->error_message,*argv);
         sge_dstring_append(option_struct->error_message,"\n");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief qevent: subscribe to the event master and print events or start trigger scripts
 *
 * @param argc the number of arguments
 * @param argv the arguments
 *
 * @return the exit status; the process ends with sge_exit()
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "qevent");
   qevent_options enabled_options;
   dstring errors = DSTRING_INIT;
   int i, gdi_setup;
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   sge_evc_class_t *evc = nullptr;

   sge_setup_sig_handlers(QEVENT);

   /* dump pid to file */
   qevent_dump_pid_file();

   /* parse command line */
   enabled_options.error_message = &errors;
   qevent_set_option_struct(&enabled_options);
   qevent_parse_command_line(argc, argv, &enabled_options);

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_terminate_handler();

   /* check if help option is set */
   if (enabled_options.help_option) {
      qevent_show_usage();
      sge_dstring_free(enabled_options.error_message);
      sge_exit(0);
   }

   /* are there command line parsing errors ? */
   if (sge_dstring_get_string(enabled_options.error_message)) {
      ERROR("%s", sge_dstring_get_string(enabled_options.error_message) );
      qevent_show_usage();
      sge_dstring_free(enabled_options.error_message);
      sge_exit(1);
   }


   // select primary DS
   ocs::DataStore::select_active_ds(ocs::DataStore::Id::GLOBAL);

   /* setup event client */
   gdi_setup = ocs::gdi::ClientBase::setup_and_enroll(QEVENT, MAIN_THREAD, &alp);
   if (gdi_setup != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_dstring_free(enabled_options.error_message);
      sge_exit(1);
   }
   if (false == sge_gdi2_evc_setup(&evc, EV_ID_ANY, &alp, nullptr)) {
      answer_list_output(&alp);
      sge_dstring_free(enabled_options.error_message);
      sge_exit(1);
   }

   /* ok, start over ... */
   /* check for testsuite option */

   if (enabled_options.testsuite_option) {
      /* only for testsuite */
      qevent_testsuite_mode(evc);
      sge_dstring_free(enabled_options.error_message);
      sge_exit(0);
   }

   /* check for subscribe option */
   if (enabled_options.subscribe_option) {
      /* only for testsuite */
      qevent_subscribe_mode(evc);
      sge_dstring_free(enabled_options.error_message);
      sge_exit(0);
   }

   /* check for monitor-all option */
   if (enabled_options.monitor_all_option) {
      qevent_monitor_all_mode(evc);
      sge_dstring_free(enabled_options.error_message);
      sge_exit(0);
   }

   if (enabled_options.trigger_option_count > 0) {
      sge_mirror_initialize(evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
      evc->ec_set_busy_handling(evc, EV_BUSY_UNTIL_ACK);

      /* put out information about -trigger option */
      for (i=0;i<enabled_options.trigger_option_count;i++) {
         INFO("trigger script for %s events: %s\n", qevent_get_event_name((enabled_options.trigger_option_events)[i]), (enabled_options.trigger_option_scripts)[i]);
         switch((enabled_options.trigger_option_events)[i]) {
            case QEVENT_JB_END:

               {
                  /* build mask for the job structure to contain only the needed elements */
                  // CS-3031: all range lists that job_is_enrolled() reads, the
                  // mirror calls it for the DEL event of a task it does not hold
                  const auto what = ocs::tom::what<JB_job_number, JB_ja_tasks, JB_ja_structure, JB_ja_n_h_ids,
                                                   JB_ja_u_h_ids, JB_ja_s_h_ids, JB_ja_o_h_ids, JB_ja_a_h_ids,
                                                   JB_ja_template>();

                  /* register for job events */
                  ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_JOB, analyze_jatask_event, nullptr,
                                                                  nullptr, nullptr, what.get()), evc);
                  evc->ec_set_flush(evc, sgeE_JOB_DEL,true, 1);

                  /* the mirror interface registers more events, than we need,
                     thus we free the ones, we do not need */
                /*  evc->ec_unsubscribe(evc, sgeE_JOB_LIST); */
                  evc->ec_unsubscribe(evc, sgeE_JOB_MOD);
                  evc->ec_unsubscribe(evc, sgeE_JOB_USAGE);
                  evc->ec_unsubscribe(evc, sgeE_JOB_FINAL_USAGE);
                  evc->ec_unsubscribe(evc, sgeE_JOB_FINISH);
                  evc->ec_unsubscribe(evc, sgeE_JOB_URGENCY_MOD);
                  evc->ec_unsubscribe(evc, sgeE_JOB_TICKETS_MOD);
               /*   evc->ec_unsubscribe(evc, sgeE_JOB_ADD); */
               }
               break;
            case QEVENT_JB_TASK_END:

               {
                  /* build mask for the job structure to contain only the needed elements */
                  const auto what = ocs::tom::what<JAT_status>();
                  /* register for JAT events */
                  ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_JATASK, analyze_jatask_event,
                                                                  nullptr, nullptr, nullptr, what.get()), evc);
                  evc->ec_set_flush(evc, sgeE_JATASK_DEL,true, 1);

                  /* the mirror interface registers more events, than we need,
                     thus we free the ones, we do not need */
                  evc->ec_unsubscribe(evc, sgeE_JATASK_ADD);
                  evc->ec_unsubscribe(evc, sgeE_JATASK_MOD);
               }
               break;
         }
      }

      while(!shut_me_down) {
         sge_mirror_error error = sge_mirror_process_events(evc);
         if (error == SGE_EM_TIMEOUT && !shut_me_down ) {
            sleep(10);
            continue;
         }
      }

      ocs_qevent_mirror_shutdown(evc);

      sge_dstring_free(enabled_options.error_message);
      sge_exit(0);
      return 0;
   }


   ERROR("no option selected\n" );
   qevent_show_usage();
   sge_dstring_free(enabled_options.error_message);
   sge_exit(1);
   return 1;
}

static const char* qevent_get_event_name(int event) {
   switch(event) {
      case QEVENT_JB_END:
         return "JB_END";
      case QEVENT_JB_TASK_END:
         return "JB_TASK_END";
   }
   return "unexpected event id";
}

/**
 * @brief Deregister from qmaster and shut the mirror down, also after SIGINT or SIGTERM
 *
 * The signal handler makes the commlib ignore all timeouts, so that the event loop ends at once. With timeouts
 * ignored, the commlib shutdown closes the connection to qmaster without the connection close handshake, at best
 * right after writing the exit message of the event client. qmaster deletes the messages of a closed connection
 * that its listener did not fetch yet, so the exit message was sometimes lost, and the event client stayed
 * registered until its acknowledge timeout (CS-3352). The event loop is over here, so the timeouts are honoured
 * again: qmaster answers the handshake only after it fetched the exit message. With a qmaster that does not
 * answer, the shutdown now waits for the commlib shutdown timeout; a second CTRL-C ends the wait.
 *
 * @param evc the event client; destroyed and nullptr on return
 */
static void ocs_qevent_mirror_shutdown(sge_evc_class_t *&evc) {
   cl_com_ignore_timeouts(false);
   sge_mirror_shutdown(&evc);
}

/**
 * @brief End qevent with exit status 1 if a subscription failed
 *
 * Without the subscription qevent would wait for events that never come (CS-3380). sge_mirror_subscribe() logged
 * the cause already.
 *
 * @param ret the result of sge_mirror_subscribe()
 * @param evc the event client; shut down before the exit
 */
static void ocs_qevent_check_subscribe(const sge_mirror_error ret, sge_evc_class_t *&evc) {
   if (ret != SGE_EM_OK) {
      CRITICAL(MSG_MIRROR_SUBSCRIBEFAILED_SS, "qevent", sge_mirror_strerror(ret));
      ocs_qevent_mirror_shutdown(evc);
      sge_exit(1);
   }
}

/**
 * @brief `-testsuite` mode: print job and task events and the event client state
 *
 * @param evc the event client; destroyed and nullptr on return
 */
static void qevent_testsuite_mode(sge_evc_class_t *&evc) {
   DENTER(TOP_LAYER);

#ifndef QEVENT_SHOW_ALL
   uint64_t timestamp;
#endif

#ifndef QEVENT_SHOW_ALL
   // The job events of one event package are written at once, ECL_STATE flushes them. A reader
   // like the throughput check then gets one package with one read instead of one read per line.
   setvbuf(stdout, nullptr, _IOFBF, 64 * 1024);
#endif

   sge_mirror_initialize(evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

#ifdef QEVENT_SHOW_ALL
   ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_ALL, print_event, nullptr, nullptr, nullptr,
                                                   nullptr), evc);
#else /* QEVENT_SHOW_ALL */
   {
      // CS-3031: all range lists that job_is_enrolled() reads, the mirror
      // calls it for the DEL event of a task it does not hold
      const auto job_what = ocs::tom::what<JB_job_number, JB_host, JB_category, JB_project, JB_ja_tasks,
                                           JB_ja_structure, JB_ja_n_h_ids, JB_ja_u_h_ids, JB_ja_s_h_ids,
                                           JB_ja_o_h_ids, JB_ja_a_h_ids, JB_ja_template>();
      ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_JOB, print_jatask_event, nullptr, nullptr, nullptr,
                                                      job_what.get()), evc);

      const auto jat_what = ocs::tom::what<JAT_status, JAT_task_number>();
      ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_JATASK, print_jatask_event, nullptr, nullptr,
                                                      nullptr, jat_what.get()), evc);
   }

   // There are some JOB events we are not interested in.
   evc->ec_unsubscribe(evc, sgeE_JOB_USAGE);
   evc->ec_unsubscribe(evc, sgeE_JOB_FINAL_USAGE);
   evc->ec_unsubscribe(evc, sgeE_JOB_URGENCY_MOD);
   evc->ec_unsubscribe(evc, sgeE_JOB_TICKETS_MOD);

   // We want a 5-second event delivery interval.
   evc->ec_set_edtime(evc, 5);

   // And have our events flushed immediately (after max. 1 second)
   evc->ec_set_flush(evc, sgeE_JATASK_MOD, true, 1);
   evc->ec_set_flush(evc, sgeE_JOB_FINISH, true, 1);
   evc->ec_set_flush(evc, sgeE_JOB_ADD, true, 1);
   evc->ec_set_flush(evc, sgeE_JOB_DEL, true, 1);

#endif /* QEVENT_SHOW_ALL */

   while (!shut_me_down) {
      sge_mirror_error error = sge_mirror_process_events(evc);
      if (error == SGE_EM_TIMEOUT && !shut_me_down) {
         sleep(10);
         continue;
      }

#ifndef QEVENT_SHOW_ALL
      timestamp = sge_get_gmt64();
      fprintf(stdout,"ECL_STATE (jobs_running=%ld:jobs_registered=%ld:ECL_TIME=" sge_u64 ")\n",
              Global_jobs_running, Global_jobs_registered, timestamp);
      fflush(stdout);
#endif
   }

   ocs_qevent_mirror_shutdown(evc);
   DRETURN_VOID;
}

/**
 * @brief `-sm` mode: subscribe and unsubscribe in a loop, to exercise the event master
 *
 * Not a diagnostic mode. It walks `event_type` through every `SGE_TYPE_*` value,
 * subscribing one more each time round, then unsubscribes them all and starts
 * over. The point is to keep the qmaster's subscription bookkeeping changing
 * under load, which is what the testsuite wants to exercise; the events
 * themselves are printed but not otherwise used.
 *
 * @param evc the event client to subscribe through; destroyed and nullptr on return
 *
 * @note MT-NOTE: qevent_subscribe_mode() is not MT safe
 *
 * @bug ???
 */
static void qevent_subscribe_mode(sge_evc_class_t *&evc) {
   DENTER(TOP_LAYER);

   int event_type = SGE_TYPE_FIRST;

   sge_mirror_initialize(evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
   ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_SHUTDOWN, print_event, nullptr, nullptr, nullptr,
                                                   nullptr), evc);

   while(!shut_me_down) {
      sge_mirror_error error = sge_mirror_process_events(evc);
      // a shutdown event deregistered the event client, do not subscribe again
      if (!shut_me_down) {
         // the last type subscribed is SGE_TYPE_ALL; SGE_TYPE_NONE is no type and was refused (CS-3380)
         if (event_type < SGE_TYPE_ALL) {
            event_type++;
            printf("Subscribe event_type: %d\n", event_type);
            error = sge_mirror_subscribe(evc, (sge_object_type)event_type, print_event, nullptr, nullptr, nullptr, nullptr);
            // a type without events (job scripts, submit users, procedures) cannot be subscribed, it is skipped
            if (error != SGE_EM_NOT_INITIALIZED) {
               ocs_qevent_check_subscribe(error, evc);
            }
         } else {
            event_type = SGE_TYPE_FIRST;
            printf("Unsubscribe all event_types\n");
            error = sge_mirror_unsubscribe(evc, SGE_TYPE_ALL);
         }
      }
      if (error == SGE_EM_TIMEOUT && !shut_me_down) {
         printf("error was SGE_EM_TIMEOUT\n");
         sleep(10);
         continue;
      }
   }

   ocs_qevent_mirror_shutdown(evc);
   DRETURN_VOID;
}

/** @brief Subscribe to and print every event (diagnostic / testsuite mode).
 *
 * Subscribes to all event types (SGE_TYPE_ALL) and prints a one-line
 * description of every received event via print_event(), e.g.
 * "<n>. EVENT MOD PROJECT <name>" for a sgeE_PROJECT_MOD event. The function
 * blocks and keeps processing events until the client is shut down.
 *
 * Unlike the testsuite mode (-ts) and subscribe mode (-sm), which only
 * register for JOB and JATASK events, this mode makes every event type
 * observable. It is used by the testsuite to watch event types that are
 * otherwise invisible through qevent (e.g. PROJECT_MOD, see CS-2266).
 *
 * @param evc the enrolled event client to subscribe with and run; destroyed and nullptr on return
 */
static void qevent_monitor_all_mode(sge_evc_class_t *&evc) {
   DENTER(TOP_LAYER);

   sge_mirror_initialize(evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
   ocs_qevent_check_subscribe(sge_mirror_subscribe(evc, SGE_TYPE_ALL, print_event, nullptr, nullptr, nullptr,
                                                   nullptr), evc);

   // Deliver events quickly and flush PROJECT_MOD immediately, so that an
   // observer (e.g. the testsuite) sees them within a scheduler interval
   // instead of waiting for the default event delivery interval.
   evc->ec_set_edtime(evc, 2);
   evc->ec_set_flush(evc, sgeE_PROJECT_MOD, true, 1);

   while (!shut_me_down) {
      sge_mirror_error error = sge_mirror_process_events(evc);
      if (error == SGE_EM_TIMEOUT && !shut_me_down) {
         sleep(10);
         continue;
      }
   }

   ocs_qevent_mirror_shutdown(evc);
   DRETURN_VOID;
}
