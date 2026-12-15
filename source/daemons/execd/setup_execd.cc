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
 * @brief Bringing the daemon up, and adopting the jobs already running here
 */
#include <cstring>
#include <optional>
#include <string>

#include "uti/ocs_OpenSSL.h"
#include "uti/ocs_Topo.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_utility.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_PET.h"

#include "gdi/ocs_gdi_ClientBase.h"
#include "gdi/ocs_gdi_ClientExecd.h"

#include "spool/classic/read_write_job.h"

#include "job_report_execd.h"
#include "execd_ck_to_do.h"
#include "setup_execd.h"
#include "reaper_execd.h"
#include "execution_states.h"
#include "sge.h"
#include "msg_daemons_common.h"
#include "msg_execd.h"

extern char execd_spool_dir[SGE_PATH_MAX];

static char execd_messages_file[SGE_PATH_MAX];

/*-------------------------------------------------------------------*/
/** @brief Bring the daemon up as far as it can get without the master daemon
 *
 * Everything which needs the configuration of the host belongs in
 * #sge_setup_sge_execd_after_register: the configuration can only be fetched once the host is
 * known to the master daemon, which for a host that adds itself to the cluster is only the case
 * after the registration. See the qmaster_params AUTO_ADD_HOSTS.
 */
void sge_setup_sge_execd_before_register() {
   DENTER(TOP_LAYER);

   /* TODO: is this the right place to switch the user ?
            ports below 1024 ok */

   /*
   ** switch to admin user
   */
   if (sge_switch2admin_user()) {
      CRITICAL(SFNMAX, MSG_ERROR_CANTSWITCHTOADMINUSER);
      /* TODO: remove */
      sge_exit(1);
   }

   DRETURN_VOID;
}

/** @brief Bring the daemon up: spool directory, configuration, and what is already running
 * @param tmp_err_file_name where to log until the real log file is known
 */
void sge_setup_sge_execd_after_register(const char *tmp_err_file_name) {
   DENTER(TOP_LAYER);

   int allowed_get_conf_errors = 5;
   const char *unqualified_hostname = component_get_unqualified_hostname();

   ocs::tom::ListPtr<ocs::tom::CONF> conf_list;
   while (ocs::gdi::ClientExecd::gdi_wait_for_conf(&conf_list)) {
      if (allowed_get_conf_errors-- <= 0) {
         CRITICAL(SFNMAX, MSG_EXECD_CANT_GET_CONFIGURATION_EXIT);
         /* TODO: remove */
         sge_exit(1);
      }
      sleep(1);
      ocs::gdi::ClientBase::gdi_get_act_master_host(true);
   }
   // the configuration list goes to a process-lifetime global of the execd, which stays untyped;
   // the list it held before is freed
   ocs::tom::ListPtr<ocs::tom::CONF> old_conf_list(Execd_Config_List);
   Execd_Config_List = conf_list.release();
   old_conf_list.reset();
   sge_show_conf();

   // Set fake topology and trigger reinit of HWLOC
#if defined(OCS_HWLOC)
   std::string topo_file = mconf_get_topology_file();
   ocs::Topo::set_fake_topo_file(topo_file);
#endif

   /* get aliased hostname */
   /* TODO: is this call needed ? */
   reresolve_qualified_hostname();
   const std::optional<std::string> spool_dir_conf = mconf_get_execd_spool_dir();
   const char *spool_dir = ocs_conf_c_str(spool_dir_conf);

   DPRINTF("chdir(\"/\")----------------------------\n");
   sge_chdir_exit("/",1);
   DPRINTF("Making directories----------------------------\n");
   sge_mkdir(spool_dir, 0755, true, false);
   DPRINTF("chdir(\"%s\")----------------------------\n", spool_dir);
   sge_chdir_exit(spool_dir,1);
   sge_mkdir(unqualified_hostname, 0755, true, false);
   DPRINTF("chdir(\"%s\",me.unqualified_hostname)--------------------------\n", unqualified_hostname);
   sge_chdir_exit(unqualified_hostname, 1); 
   /* having passed the  previous statement we may 
      log messages into the ERR_FILE  */
   if ( tmp_err_file_name != nullptr) {
      sge_copy_append((char*)tmp_err_file_name, ERR_FILE, SGE_MODE_APPEND);
   }
   sge_switch2start_user();
   if ( tmp_err_file_name != nullptr) {
      unlink(tmp_err_file_name);
   }
   sge_switch2admin_user();
   log_state_set_log_as_admin_user(1);
   snprintf(execd_messages_file, sizeof(execd_messages_file), "%s/%s/%s", spool_dir, unqualified_hostname, ERR_FILE);
   log_state_set_log_file(execd_messages_file);
#if defined(OCS_WITH_OPENSSL)
   // OpenSSL was loaded when connecting to qmaster, now we can log it into the messages file
   ocs::uti::OpenSSL::log_library_info();
#endif
   snprintf(execd_spool_dir, sizeof(execd_spool_dir), "%s/%s", spool_dir, unqualified_hostname);
   
   DPRINTF("Making directories----------------------------\n");
   sge_mkdir(EXEC_DIR, 0775, true, false);
   sge_mkdir(JOB_DIR, 0775, true, false);
   sge_mkdir(ACTIVE_DIR,  0775, true, false);

#if defined(OCS_HWLOC)
   // load the processor topology now and not only with the first load report or job start
   if (!ocs::Topo::has_topology_information()) {
      DPRINTF("Couldn't initialize topology-----------------------\n");
   }
#endif

   DRETURN_VOID;
}

/**
 * @brief Take over a job that was already running when the daemon started
 *
 * Its shepherd is still alive and its active_jobs directory is still there, so
 * the job is adopted rather than restarted.
 *
 * The signature is the one job_list_read_from_disk() calls through its function pointer.
 *
 * @param job_raw the job (`JB`)
 * @return 0 on success
 */
int job_initialize_job(ocs::tom::ElementData *job_raw) {
   DENTER(TOP_LAYER);
   const ocs::tom::Element<ocs::tom::JB> job(job_raw);
   uint32_t job_id;

   job_id = job.get<JB_job_number>(); 
   for (const auto ja_task : job.get<JB_ja_tasks>()) {
      uint32_t ja_task_id;

      ja_task_id = ja_task.get<JAT_task_number>();

      add_job_report(job_id, ja_task_id, nullptr, job);
                                                                                      /* add also job reports for tasks */
      for (const auto pe_task : ja_task.get<JAT_task_list>()) {
         add_job_report(job_id, ja_task_id, pe_task.get<PET_id>(), job);
      }

      if (mconf_get_simulate_jobs()) {
         /* nothing to do for simulated jobs */
         continue;
      }

      /* does active dir exist ? */
      if (ja_task.get<JAT_status>() == JRUNNING ||
          ja_task.get<JAT_status>() == JWAITING4OSJID) {
         SGE_STRUCT_STAT stat_buffer;
         const auto active_dir = sge_get_file_path(JOB_ACTIVE_DIR, FORMAT_DEFAULT, SPOOL_WITHIN_EXECD, job_id,
                                                   ja_task_id, nullptr);
         if (SGE_STAT(active_dir.c_str(), &stat_buffer)) {
            /* lost active directory - initiate cleanup for job */
            execd_job_run_failure(job, ja_task, nullptr,
                                  "lost active dir of running " "job", GFSTATE_HOST);
            continue;
         }
      }

#ifdef COMPILE_DC
      {
         int ret;
         /* register still running jobs at ptf */
         if (ja_task.get<JAT_status>() == JRUNNING) {
            ret = register_at_ptf(job, ja_task, nullptr);
            if (ret) {
               ERROR(MSG_JOB_XREGISTERINGJOBYATPTFDURINGSTARTUP_SU, (ret == 1 ? MSG_DELAYED : MSG_FAILED), job_id);
            }
         }
         for (const auto pe_task : ja_task.get<JAT_task_list>()) {
            if (pe_task.get<PET_status>() == JRUNNING) {
               ret=register_at_ptf(job, ja_task, pe_task);
               if (ret) {
                  ERROR(MSG_JOB_XREGISTERINGJOBYTASKZATPTFDURINGSTARTUP_SUS, (ret == 1 ? MSG_DELAYED : MSG_FAILED),
                        job_id, pe_task.get<PET_id>());
               }
            }
         }
      }
#endif
   }     
   DRETURN(0);
}
