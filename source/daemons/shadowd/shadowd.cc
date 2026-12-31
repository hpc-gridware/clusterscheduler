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
 * @brief sge_shadowd - take over the qmaster when the host running it stops answering
 *
 * A shadow daemon runs on every host listed in `shadow_masters`. It does
 * nothing but watch the qmaster heartbeat file, and when the heartbeat stops
 * changing for long enough it tries to become the new qmaster host.
 *
 * The three intervals below are what keeps that from happening by accident,
 * and the lock file is what keeps two shadow daemons from both winning. Before
 * starting a qmaster this one re-reads the heartbeat, re-checks the
 * `act_qmaster` file and probes whether the old qmaster is still listening -
 * so a qmaster that was merely slow does not get a second instance.
 */
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <cstdlib>
#include <sys/stat.h>
#include <ctime>
#include <netdb.h>
#include <fcntl.h>

#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_hostname.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_startup_progress.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#if defined(OCS_WITH_OPENSSL)
#   include "uti/ocs_OpenSSL.h"
#endif
#include "uti/sge.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_daemonize.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "comm/cl_commlib.h"

#include "sig_handlers.h"
#include "qmaster_heartbeat.h"
#include "lock.h"
#include "startprog.h"
#include "shutdown.h"
#include "msg_common.h"
#include "msg_shadowd.h"
#include "ocs_Bootstrap.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#   include "sge_string.h"
#endif

#ifndef FALSE
/** @brief Boolean false, for the platforms whose headers do not define it */
#   define FALSE 0
#endif

#ifndef TRUE
/** @brief Boolean true, for the platforms whose headers do not define it */
#   define TRUE  1
#endif

/** @brief Seconds between two reads of the heartbeat file
 *
 * Overridable with `SGE_CHECK_INTERVAL`, which the testsuite uses to make a
 * takeover happen in seconds rather than minutes.
 */
#define CHECK_INTERVAL      60

/** @brief Seconds the heartbeat may stand still before a takeover is considered
 *
 * Overridable with `SGE_GET_ACTIVE_INTERVAL`.
 */
#define GET_ACTIVE_INTERVAL 240

/** @brief Seconds to wait again after a heartbeat was found unchanged
 *
 * Added to #GET_ACTIVE_INTERVAL for the next round, so a qmaster that is
 * merely busy gets a second chance before its host is declared dead.
 * Overridable with `SGE_DELAY_TIME`. It does not have to cover the startup
 * time of sge_qmaster: a qmaster that is starting up is watched through its
 * startup progress (CS-3623).
 */
#define DELAY_TIME          600

/** @brief Seconds the startup progress of a starting qmaster may stand still before it is taken over (CS-3623)
 *
 * Counted from the first status request that found the counter at its value. Generous, as the spool is usually
 * on NFS and a pause of the file server must never lead to a takeover. Overridable with
 * `SGE_STARTUP_STALL_TIME`.
 */
#define STARTUP_STALL_TIME  300

/** @brief What the status request to the previous master host found */
struct ocs_shadowd_probe_t {
   bool answered;     ///< the qmaster answered the status request
   bool stallable;    ///< it is starting up, before its final phases: a standing counter means it hangs
   uint64_t counter;  ///< the startup progress counter, if stallable
   long runtime;      ///< seconds the qmaster runs, if it answered; a smaller value means another instance
};

/** @brief The startup progress of a starting qmaster, as the status requests found it (CS-3623) */
struct ocs_shadowd_startup_watch_t {
   bool watching;          ///< a starting qmaster is followed
   std::string host;       ///< its host
   uint64_t counter;       ///< the counter seen last
   time_t since;           ///< when the counter was first seen at its value
   time_t last_request;    ///< when the counter was seen last
   int requests;           ///< how many requests in a row found the counter at its value
   long runtime;           ///< the runtime it reported last
};

/// how many status requests in a row must find the counter of a starting qmaster at the same value (CS-3623)
constexpr int OCS_SHADOWD_STALL_REQUESTS = 3;

int main(int argc, char **argv);

static void
shadowd_exit_func(int i);

static int
check_if_valid_shadow(char *binpath, char *oldqmaster, const char *act_qmaster_file, const char *shadow_master_file,
                      const char *qualified_hostname, const char *binary_path);

static int
compare_qmaster_names(const char *act_qmaster_file, const char *old_qmaster);

static int
host_in_file(const char *, const char *);

static int
parse_cmdline_shadowd(int argc, char **argv);

static ocs_shadowd_probe_t
shadowd_is_old_master_enrolled(int sge_test_heartbeat, int sge_qmaster_port, char *oldqmaster);

/**
 * @brief Log that the state of the previous qmaster is unknown, at most every ten minutes (CS-1577)
 *
 * The shadowd asks the qmaster every check interval; one ERROR per check would flood the log.
 *
 * @param qmaster_host the host of the qmaster that could not be asked
 * @param reason why the status request could not be sent
 */
static void
ocs_shadowd_log_status_unknown(const char *qmaster_host, const char *reason) {
   DENTER(TOP_LAYER);

   static time_t last_logged = 0;
   const time_t now = time(nullptr);
   if (last_logged == 0 || now - last_logged >= 600) {
      ERROR(MSG_SHADOWD_STATUSUNKNOWN_SS, qmaster_host, reason);
      last_logged = now;
   }
   DRETURN_VOID;
}

/**
 * @brief Choose the commlib framework for the status request to a qmaster, as the bootstrap file demands (CS-1577)
 *
 * With security mode `tls` the qmaster accepts TLS connections only, so the status request has to be sent
 * through a TLS handle that verifies the qmaster with the certificate of the qmaster on @p qmaster_host. The
 * certificate is configured anew for every request, as the master host changes with every takeover. Without
 * `tls` the request goes through a plain TCP handle, as before. A missing certificate of the qmaster is a failure:
 * without it the qmaster cannot be verified, and a request that fails for that reason says nothing about the
 * qmaster. So is a shadowd built without OpenSSL in a cluster with `tls`.
 *
 * @param qmaster_host the host of the qmaster to be asked, as the `act_qmaster` file names it
 * @param sge_qmaster_port port of the qmaster
 * @param[out] framework the framework the handle for the request has to use
 * @param[out] reason why the TLS configuration failed, if it failed
 * @return true if the handle can be created, false if the TLS configuration failed
 */
static bool
ocs_shadowd_status_framework(const char *qmaster_host, const int sge_qmaster_port, cl_framework_t &framework,
                             std::string &reason) {
   DENTER(TOP_LAYER);

   framework = CL_CT_TCP;
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_TLS)) {
#if defined(OCS_WITH_OPENSSL)
      std::string cert_path;
      ocs::uti::OpenSSL::build_cert_path(cert_path, nullptr, qmaster_host, to_cstr(QMASTER));
      if (cert_path.empty() || !sge_is_file(cert_path.c_str())) {
         reason = "the certificate " + cert_path + " of the qmaster does not exist";
         DRETURN(false);
      }
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      if (ocs::gdi::ClientServerBase::gdi_setup_tls_config(true, false, &alp, component_get_qualified_hostname(), 0,
                                                           qmaster_host, static_cast<uint32_t>(sge_qmaster_port),
                                                           to_cstr(QMASTER)) != CL_RETVAL_OK) {
         reason = "the TLS setup failed";
         answer_list_output(&alp);
         DRETURN(false);
      }
      framework = CL_CT_SSL_TLS;
#else
      // a request through TCP would fail and look like a qmaster that does not answer: the state is unknown
      reason = "TLS is not built in";
      DRETURN(false);
#endif
   }
   DRETURN(true);
}

/** @brief Ask the previous master host whether its qmaster still answers, and whether it is starting up
 *
 * Sends a status request (SIM) to the qmaster on @p oldqmaster through a handle of its own. A qmaster that does
 * not answer is taken over. A qmaster that answers with status STARTING reports its startup progress counter
 * in the info (CS-3623); the caller takes it over only when the counter stands still, and only in a phase the
 * qmaster reports as takeable, see ocs_startup_progress_may_take_over().
 * The handle uses TLS if the bootstrap file demands it (CS-1577). When the request cannot be sent at all, the
 * state of the qmaster is unknown: it counts as running and is not taken over, a later check asks again.
 *
 * @param sge_test_heartbeat value of SGE_TEST_HEARTBEAT_TIMEOUT; above 0 the qmaster counts as not running (tests)
 * @param sge_qmaster_port   port of the qmaster
 * @param oldqmaster         the previous master host
 * @return whether the qmaster answered (or could not be asked), whether it may be taken over for a standing
 *         counter, and its startup progress counter
 */
static ocs_shadowd_probe_t
shadowd_is_old_master_enrolled(int sge_test_heartbeat, int sge_qmaster_port, char *oldqmaster) {
   DENTER(TOP_LAYER);

   cl_com_handle_t *handle = nullptr;
   std::unique_ptr<ocs::comm::StatusInfo> status;
   int ret;
   ocs_shadowd_probe_t probe{false, false, 0, 0};
   int commlib_error = CL_RETVAL_OK;

   /*
    * This is for testsuite testing to simulate qmaster outage.
    * For testing the environment variable SGE_TEST_HEARTBEAT_TIMEOUT
    * has to be set!
    */
   if (sge_test_heartbeat > 0) {
      DRETURN(probe);
   }

   // when in doubt, no takeover: a request that cannot be sent says nothing about the qmaster
   cl_framework_t framework = CL_CT_TCP;
   if (std::string reason; !ocs_shadowd_status_framework(oldqmaster, sge_qmaster_port, framework, reason)) {
      ocs_shadowd_log_status_unknown(oldqmaster, reason.c_str());
      probe.answered = true;
      DRETURN(probe);
   }
   handle = cl_com_create_handle(&commlib_error, framework, CL_CM_CT_MESSAGE, false, sge_qmaster_port, CL_TCP_DEFAULT,
                                 to_cstr(SHADOWD), 0, 1, 0);
   if (handle == nullptr) {
      ocs_shadowd_log_status_unknown(oldqmaster, ocs::comm::error_text(commlib_error));
      probe.answered = true;
      DRETURN(probe);
   }

   DPRINTF("Try to send status information message to previous master host " SFQ " to port %d\n", oldqmaster,
           sge_qmaster_port);
   ret = cl_commlib_get_endpoint_status(handle, oldqmaster, to_cstr(QMASTER), 1, status);
   if (ret != CL_RETVAL_OK) {
      DPRINTF("cl_commlib_get_endpoint_status() returned " SFN4 "\n", ocs::comm::error_text(ret));
      DPRINTF("old qmaster not responding - No master found\n");
   } else {
      DPRINTF("old qmaster is still running\n");
      probe.answered = true;
   }

   if (status != nullptr) {
      DPRINTF("endpoint is up since %ld seconds and has status %ld\n", status->runtime, status->application_status);
      // a starting qmaster whose progress cannot be read counts as running, as before CS-3623
      probe.runtime = status->runtime;
      if (probe.answered && status->info &&
          ocs_startup_progress_may_take_over(status->application_status, status->info->c_str(), nullptr,
                                             &probe.counter)) {
         probe.stallable = true;
         DPRINTF("old qmaster is starting up, startup progress " SFN "\n", status->info->c_str());
      }
      status.reset();
   }

   cl_commlib_shutdown_handle(handle, false);

   DRETURN(probe);
}

/**
 * @brief Decide from a status request whether the previous qmaster is alive (CS-3623)
 *
 * - A qmaster that did not answer is dead and is taken over, as before.
 * - A qmaster that answered with status STARTING is alive as long as its startup progress counter moves. When
 *   the counter stood still for @p stall_time seconds, the qmaster hangs while it loads and is taken over. The
 *   time is counted from the first status request that found the counter at its value, so a loading qmaster is
 *   never taken over, however long its startup takes. The qmaster that is started then takes over only if the
 *   counter still stands at that value (#OCS_SHADOWD_STALLED_COUNTER_ENV).
 *   The counter must also have been found at its value by at least #OCS_SHADOWD_STALL_REQUESTS requests in a row.
 * - A starting qmaster in a phase it does not mark as takeable writes to its spool or may just have decided to;
 *   it is alive whatever its counter does, because a second master would write concurrently.
 * - Any other answer, and a request that could not be sent, means alive.
 *
 * The watch starts anew for another host, for another instance of qmaster, which reports a smaller runtime, and
 * after a gap of more than two check intervals between two requests: the shadowd itself was held up, e.g. by the
 * file server, and the time without requests says nothing about the qmaster.
 *
 * @param probe what the status request found
 * @param now the time of the request
 * @param check_interval seconds between two requests while a starting qmaster is followed
 * @param stall_time seconds the counter may stand still
 * @param oldqmaster the previous master host
 * @param[in,out] watch the startup progress found by the earlier requests
 * @return true if the qmaster is alive, false if it is to be taken over
 */
static bool
ocs_shadowd_old_master_is_alive(const ocs_shadowd_probe_t &probe, const time_t now, const int check_interval,
                                const int stall_time, const char *oldqmaster, ocs_shadowd_startup_watch_t &watch) {
   DENTER(TOP_LAYER);

   if (!probe.answered) {
      watch.watching = false;
      DRETURN(false);
   }
   if (!probe.stallable) {
      watch.watching = false;
      DRETURN(true);
   }
   if (!watch.watching || probe.counter != watch.counter || probe.runtime < watch.runtime ||
       watch.host != oldqmaster || now - watch.last_request > 2 * check_interval) {
      watch.watching = true;
      watch.host = oldqmaster;
      watch.counter = probe.counter;
      watch.since = now;
      watch.last_request = now;
      watch.requests = 1;
      watch.runtime = probe.runtime;
      DRETURN(true);
   }
   watch.runtime = probe.runtime;
   watch.last_request = now;
   watch.requests++;
   if (now - watch.since < stall_time || watch.requests < OCS_SHADOWD_STALL_REQUESTS) {
      DRETURN(true);
   }
   WARNING(MSG_SHADOWD_STARTUPSTALLED_SLI, oldqmaster, watch.counter, static_cast<int>(now - watch.since));
   DRETURN(false);
}

/*----------------------------------------------------------------------------*/

/**
 * @brief Entry point of the shadow daemon
 *
 * Watches the qmaster heartbeat and takes over as qmaster when this host is the next candidate.
 *
 * @param argc number of command line arguments
 * @param argv the command line arguments
 * @return the exit status
 */
int
main(int argc, char **argv) {
   DENTER_MAIN(TOP_LAYER, "sge_shadowd");

   int heartbeat = 0;
   int last_heartbeat = 0;
   int latest_heartbeat = 0;
   int ret = 0;
   int delay = 0;
   // CS-3623: the startup progress of a previous qmaster that answered with status STARTING
   ocs_shadowd_startup_watch_t startup_watch{false, "", 0, 0, 0, 0, 0};
/*    const char *cp; */
   char shadowd_pidfile[SGE_PATH_MAX];
   pid_t shadowd_pid;

#if 1

   static int check_interval = CHECK_INTERVAL;
   static int get_active_interval = GET_ACTIVE_INTERVAL;
   static int delay_time = DELAY_TIME;
   static int startup_stall_time = STARTUP_STALL_TIME;
   static int sge_test_heartbeat = 0;

   char binpath[SGE_PATH_MAX];
   char oldqmaster[SGE_PATH_MAX];

   char shadow_err_file[SGE_PATH_MAX];
   char qmaster_out_file[SGE_PATH_MAX];

#endif

   ocs::tom::ListPtr<ocs::tom::AN> alp;

   /* initialize recovery control variables */
   {
      // strict since CS-3409: a value with text after the number is ignored, sscanf() took the number
      const auto from_env = [](const char *const variable, int &target) {
         const char *const s = getenv(variable);
         if (int val = 0; s != nullptr && ocs::uti::parse_number(s, val)) {
            target = val;
         }
      };
      from_env("SGE_CHECK_INTERVAL", check_interval);
      from_env("SGE_GET_ACTIVE_INTERVAL", get_active_interval);
      from_env("SGE_DELAY_TIME", delay_time);
      from_env("SGE_STARTUP_STALL_TIME", startup_stall_time);
      // a stall time of 0 would take over a starting qmaster at the second request; at least two check intervals
      // and at least a minute (CS-3623)
      if (const int lower_bound = std::max(2 * check_interval, 60); startup_stall_time < lower_bound) {
         WARNING(MSG_SHADOWD_STALLTIMETOOSMALL_II, startup_stall_time, lower_bound);
         startup_stall_time = lower_bound;
      }
      from_env("SGE_TEST_HEARTBEAT_TIMEOUT", sge_test_heartbeat);
   }

   /* This needs a better solution */
   umask(022);

#ifdef __SGE_COMPILE_WITH_GETTEXT__
   /* init language output for gettext() , it will use the right language */
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */

   log_state_set_log_file(TMP_ERR_FILE_SHADOWD);

   if (ocs::gdi::ClientBase::setup(SHADOWD, MAIN_THREAD, &alp, false) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_exit(1);
   }

   /* AA: TODO: change this */
   component_set_exit_func(shadowd_exit_func);
   sge_setup_sig_handlers(SHADOWD);

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_signal_handler();

#if defined(SOLARIS)
   /* Init shared SMF libs if necessary */
   if (sge_smf_used() == 1 && sge_smf_init_libs() != 0) {
       sge_exit(1);
   }
#endif

   const char *qmaster_spool_dir = ocs::Bootstrap::get_qmaster_spool_dir();
   if (qmaster_spool_dir != nullptr) {
      const char *shadowd_name = SGE_SHADOWD;

      /* is there a running shadowd on this host (with unqualified name) */
      snprintf(shadowd_pidfile, sizeof(shadowd_pidfile), "%s/" SHADOWD_PID_FILE, qmaster_spool_dir, component_get_unqualified_hostname());

      DPRINTF("pidfilename: %s\n", shadowd_pidfile);
      if ((shadowd_pid = sge_readpid(shadowd_pidfile))) {
         DPRINTF("shadowd_pid: " sge_u32 "\n", shadowd_pid);
         if (!sge_checkprog(shadowd_pid, shadowd_name, PSCMD)) {
            CRITICAL(MSG_SHADOWD_FOUNDRUNNINGSHADOWDWITHPIDXNOTSTARTING_I, (int) shadowd_pid);
            sge_exit(1);
         }
      }

      ocs::gdi::ClientBase::prepare_enroll(&alp);

      /* is there a running shadowd on this host (with aliased name) */
      snprintf(shadowd_pidfile, sizeof(shadowd_pidfile), "%s/" SHADOWD_PID_FILE, qmaster_spool_dir, component_get_qualified_hostname());
      DPRINTF("pidfilename: %s\n", shadowd_pidfile);
      if ((shadowd_pid = sge_readpid(shadowd_pidfile))) {
         DPRINTF("shadowd_pid: " pid_t_fmt "\n", shadowd_pid);
         if (!sge_checkprog(shadowd_pid, shadowd_name, PSCMD)) {
            CRITICAL(MSG_SHADOWD_FOUNDRUNNINGSHADOWDWITHPIDXNOTSTARTING_I, (int) shadowd_pid);
            sge_exit(1);
         }
      }
   } else {
      ocs::gdi::ClientBase::prepare_enroll(&alp);
   }

   if (parse_cmdline_shadowd(argc, argv) == 1) {
      sge_exit(0);
   }

   if (qmaster_spool_dir == nullptr) {
      CRITICAL(MSG_SHADOWD_CANTREADQMASTERSPOOLDIRFROMX_S, bootstrap_get_bootstrap_file());
      sge_exit(1);
   }

   if (chdir(qmaster_spool_dir)) {
      CRITICAL(MSG_SHADOWD_CANTCHANGETOQMASTERSPOOLDIRX_S, qmaster_spool_dir);
      sge_exit(1);
   }

   if (std::string admin_err; sge_set_admin_username(ocs::Bootstrap::get_admin_user(), admin_err)) {
      CRITICAL(SFNMAX, admin_err.c_str());
      sge_exit(1);
   }

   if (sge_switch2admin_user()) {
      CRITICAL(SFNMAX, MSG_SHADOWD_CANTSWITCHTOADMIN_USER);
      sge_exit(1);
   }

   snprintf(shadow_err_file, sizeof(shadow_err_file), "messages_shadowd.%s", component_get_unqualified_hostname());
   snprintf(qmaster_out_file, sizeof(shadow_err_file), "messages_qmaster.%s", component_get_unqualified_hostname());
   sge_copy_append(TMP_ERR_FILE_SHADOWD, shadow_err_file, SGE_MODE_APPEND);
   unlink(TMP_ERR_FILE_SHADOWD);
   log_state_set_log_as_admin_user(1);
   log_state_set_log_file(shadow_err_file);

   {
      std::vector<int> fds;

      if (cl_com_set_handle_fds(cl_com_get_handle(to_cstr(SHADOWD), 0), &fds) == CL_RETVAL_OK) {
         sge_daemonize(fds.data(), fds.size());
      } else {
         sge_daemonize(nullptr, 0);
      }
   }

   /* shadowd pid file will contain aliased name */
   sge_write_pid(shadowd_pidfile);

   starting_up();

   sge_setup_sig_handlers(SHADOWD);

   last_heartbeat = get_qmaster_heartbeat(QMASTER_HEARTBEAT_FILE, 30);

   time_t last = time(nullptr); /* set time of last check time */

   delay = 0;
   while (!shut_me_down) {
      sleep(check_interval);

      /* get current heartbeat file content */
      heartbeat = get_qmaster_heartbeat(QMASTER_HEARTBEAT_FILE, 30);

      time_t now = time(nullptr);


      /* Only check when we could read the heartbeat file at least two times
       * (last_heartbeat and heartbeat) without error
       */
      if (last_heartbeat > 0 && heartbeat > 0) {

         /*
          * OK we have to heartbeat entries to check. Check times ...
          * now  = current time
          * last = last check time
          */
         // a starting qmaster is asked again after every check interval, so that its counter is followed closely
         if ((now - last) >= (startup_watch.watching ? check_interval : get_active_interval + delay)) {

            delay = 0;
            if (last_heartbeat != heartbeat) {
               // the heartbeat moves: the qmaster has finished its startup
               startup_watch.watching = false;
            }
            if (last_heartbeat == heartbeat) {
               DPRINTF("heartbeat not changed since seconds: " sge_u32 "\n", static_cast<uint32_t>(now - last));
               delay = delay_time; /* set delay time */

               /*
                * check if we are a possible new qmaster host (lock file of qmaster active, etc.)
                */
               ret = check_if_valid_shadow(binpath, oldqmaster,
                                           bootstrap_get_act_qmaster_file(),
                                           bootstrap_get_shadow_masters_file(),
                                           component_get_qualified_hostname(),
                                           ocs::Bootstrap::get_binary_path());

               if (ret == 0) {
                  /* we can start a qmaster on this host */
                  if (qmaster_lock(QMASTER_LOCK_FILE)) {
                     ERROR(SFNMAX, MSG_SHADOWD_FAILEDTOLOCKQMASTERSOMBODYWASFASTER);
                  } else {
                     int out, err;

                     /* still the old qmaster name in act_qmaster file and still the old heartbeat */
                     latest_heartbeat = get_qmaster_heartbeat(QMASTER_HEARTBEAT_FILE, 30);
                     /* TODO: what do we when there is a timeout ??? */
                     DPRINTF("old qmaster name in act_qmaster and old heartbeat\n");
                     bool take_over = false;
                     ocs_shadowd_probe_t probe{false, false, 0, 0};
                     if (!compare_qmaster_names(bootstrap_get_act_qmaster_file(), oldqmaster)) {
                        probe = shadowd_is_old_master_enrolled(sge_test_heartbeat, sge_get_qmaster_port(nullptr),
                                                               oldqmaster);
                        // the time of the request, not of the start of the round: the round may have waited
                        take_over = !ocs_shadowd_old_master_is_alive(probe, time(nullptr), check_interval,
                                                                     startup_stall_time, oldqmaster, startup_watch) &&
                                    latest_heartbeat == heartbeat;
                     }
                     if (take_over) {
                        startup_watch.watching = false;
                        // SGE_PREFIX and the program name are constants, no fixed buffer needed
                        std::string qmaster_name = std::string(SGE_PREFIX) + to_cstr(QMASTER);
                        DPRINTF("qmaster_name: " SFN "\n", qmaster_name.c_str());

                        /*
                         * open logfile as admin user for initial qmaster/schedd
                         * startup messages
                         */
                        out = SGE_OPEN3(qmaster_out_file, O_CREAT | O_WRONLY | O_APPEND,
                                        0644);
                        err = out;
                        if (out == -1) {
                           /*
                            * First priority is the master restart
                            * => ignore this error
                            */
                           out = 1;
                           err = 2;
                        }

                        // a qmaster that still answers is taken over only for a standing counter: the new qmaster
                        // gets the counter and takes over only if it still stands there (CS-3623)
                        if (probe.answered) {
                           setenv(OCS_SHADOWD_STALLED_COUNTER_ENV, std::to_string(probe.counter).c_str(), 1);
                        }
                        sge_switch2start_user();
                        ret = startprog(out, err, nullptr, binpath, qmaster_name.data(), nullptr);
                        sge_switch2admin_user();
                        unsetenv(OCS_SHADOWD_STALLED_COUNTER_ENV);
                        if (ret) {
                           ERROR(SFNMAX, MSG_SHADOWD_CANTSTARTQMASTER);
                           // no qmaster releases the lock: release it, so that this or another shadowd can try again
                           qmaster_unlock(QMASTER_LOCK_FILE);
                        }
                        close(out);
                     } else {
                        qmaster_unlock(QMASTER_LOCK_FILE);
                     }
                  }
               } else {
                  if (ret == -1) {
                     /* just log the more important failures */
                     WARNING(MSG_SHADOWD_DELAYINGSHADOWFUNCFORXSECONDS_I, delay);
                  }
               }
            }
            // a starting qmaster is followed without the delay, see above
            if (startup_watch.watching) {
               delay = 0;
            }
            /* Begin a new interval, set timers and hearbeat to current values */
            last = now;
            last_heartbeat = heartbeat;
         }
      } else {
         if (last_heartbeat < 0 || heartbeat < 0) {
            /* There was an error reading heartbeat or last_heartbeat */
            DPRINTF("can't read heartbeat file. last_heartbeat=" sge_u32 ", heartbeat=" sge_u32 "\n",
                    last_heartbeat, heartbeat);
         } else {
            DPRINTF("have to read the heartbeat file twice to check time differences\n");
         }
      }
   }

   sge_shutdown(0);

   DRETURN(EXIT_SUCCESS);
}

/*-----------------------------------------------------------------
 * shadowd_exit_func
 * function installed to be called just before exit() is called.
 *-----------------------------------------------------------------*/
static void
shadowd_exit_func(int i) {
#if defined(SOLARIS)
   if (sge_smf_used() == 1) {
      /* We don't do disable on svcadm restart */
      if (ocs_smf_instance_online_without_next_state()) {
         sge_smf_temporary_disable_instance();
      }
   }
#endif
   component_ts0_destroy();
   exit(i);
}

/*-----------------------------------------------------------------
 * compare_qmaster_names
 * see if old qmaster name and current qmaster name are still the same
 *-----------------------------------------------------------------*/
static int
compare_qmaster_names(const char *act_qmaster_file, const char *oldqmaster) {
   DENTER(TOP_LAYER);

   char newqmaster[SGE_PATH_MAX];
   int ret;

   if (ocs::gdi::ClientBase::get_qm_name(newqmaster, act_qmaster_file)) {
      WARNING(MSG_SHADOWD_CANTREADACTQMASTERFILEX_S, act_qmaster_file);
      DRETURN(-1);
   }

   ret = sge_hostcmp(newqmaster, oldqmaster);

   DPRINTF("strcmp() of old and new qmaster returns: %d\n", ret);

   DRETURN(ret);
}

/*-----------------------------------------------------------------
 * check_if_valid_shadow
 * return 0 if we are a valid shadow
 *        -1 if not
 *        -2 if lock file exits or master was running on same machine
 *-----------------------------------------------------------------*/
static int
check_if_valid_shadow(char *binpath, char *oldqmaster, const char *act_qmaster_file, const char *shadow_master_file,
                      const char *qualified_hostname, const char *binary_path) {
   DENTER(TOP_LAYER);

   struct hostent *hp;

   if (isLocked(QMASTER_LOCK_FILE)) {
      DPRINTF("lock file exits\n");
      DRETURN(-2);
   }

   /* we can't read act_qmaster file */
   if (ocs::gdi::ClientBase::get_qm_name(oldqmaster, act_qmaster_file)) {
      WARNING(MSG_SHADOWD_CANTREADACTQMASTERFILEX_S, act_qmaster_file);
      DRETURN(-1);
   }

   /* we can't resolve hostname of old qmaster */
   hp = sge_gethostbyname_retry(oldqmaster);
   if (hp == (struct hostent *) nullptr) {
      WARNING(MSG_SHADOWD_CANTRESOLVEHOSTNAMEFROMACTQMASTERFILE_SS, act_qmaster_file, oldqmaster);
      DRETURN(-1);
   }

   /* we are on the same machine as old qmaster */
   if (!strcmp(hp->h_name, qualified_hostname)) {
      sge_free_hostent(&hp);
      DPRINTF("qmaster was running on same machine\n");
      DRETURN(-2);
   }

   sge_free_hostent(&hp);


   /* we are not in the shadow master file */
   if (host_in_file(qualified_hostname, shadow_master_file)) {
      WARNING(MSG_SHADOWD_NOTASHADOWMASTERFILE_S, shadow_master_file);
      DRETURN(-1);
   }

   sge_strlcpy(binpath, binary_path, SGE_PATH_MAX); /* copy global configuration path */
   DPRINTF("" SFQ "\n", binpath);
   DPRINTF("we are a candidate for shadow master\n");

   DRETURN(0);
}

/**
 * @brief Look if the resolved host is in a file
 *
 * Every word of the file is resolved and compared with @p host. Only whether the host is listed
 * decides the result; an error when the file is closed afterwards does not change it.
 *
 * @param host the resolved host name to look for
 * @param file the file with host names, separated by blanks, tabs, commas or newlines
 *
 * The lines are read with ocs_read_line() (CS-3409), so they can have any length; before, a line longer
 * than 511 bytes was split, and a host name at the split was cut into two names.
 *
 * @return 0 if present, 1 if not, -1 if the file cannot be opened
 */
static int
host_in_file(const char *host, const char *file) {
   DENTER(TOP_LAYER);

   // a failing fclose() does not matter: the file was only read
   const std::unique_ptr<FILE, int (*)(FILE *)> fp{fopen(file, "r"), fclose};
   if (fp == nullptr) {
      DRETURN(-1);
   }

   int ret = 1;
   std::string buf;
   std::string name; // the host name as C string, reused for every name
   while (ret == 1 && ocs_read_line(fp.get(), buf)) {
      for (const std::string_view token : ocs::uti::Tokens(buf, " \t\n,")) {
         name.assign(token);
         std::string resolved_host;
         ocs::comm::HostResolve::cached_by_name(name.c_str(), &resolved_host, nullptr, nullptr, nullptr);
         if (!resolved_host.empty() && sge_hostcmp(host, resolved_host.c_str()) == 0) {
            ret = 0;
            break;
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Parse the command line of sge_shadowd; `-help` prints the usage
 *
 * @param argc the number of arguments
 * @param argv the arguments
 * @return 1 when the usage was printed (`-help`), else 0
 */
static int
parse_cmdline_shadowd(int argc, char **argv) {
   DENTER(TOP_LAYER);

   /*
   ** -help
   */
   if ((argc == 2) && !strcmp(argv[1], "-help")) {
#define PRINTITD(o, d) print_option_syntax(stdout,o,d)

      fprintf(stdout, "%s\n", ocs_feature_product_name(FS_SHORT_VERSION).c_str());

      fprintf(stdout, "%s sge_shadowd [options]\n", MSG_GDI_USAGE_USAGESTRING);

      PRINTITD(MSG_GDI_USAGE_help_OPT, MSG_GDI_UTEXT_help_OPT);
      DRETURN(1);
   }

   DRETURN(0);
}
