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
 * @brief The execution daemon's main loop: receive a message, act on it, repeat
 */

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <unistd.h>
#include <cstring>
#include <fcntl.h>

#include <string>

#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_monitor.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JB.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "comm/cl_commlib.h"

#include "msg_daemons_common.h"

#include <cinttypes>
#include "dispatcher.h"
#include "msg_execd.h"
#include "execd.h"
#include "execd_job_exec.h"
#include "execd_profiling.h"
#include "execd_ticket.h"
#include "job_report_execd.h"
#include "execd_signal_queue.h"
#include "execd_reconnect.h"
#include "execd_kill_execd.h"
#include "execd_get_new_conf.h"
#include "execd_ck_to_do.h"
#include "load_avg.h"
#include "ocs_Bootstrap.h"
#include "sig_handlers.h"
#include "tom/ocs_PackCore.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#endif

/** @brief Shortest interval between two checks that qmaster is still there */
#define SGE_EXECD_ALIVE_CHECK_MIN_INTERVAL 2*60
/** @brief How long to wait after losing contact before checking again */
#define SGE_EXECD_ALIVE_CHECK_DELAY 30
/** @brief How long finished-job reports are held back after a qmaster restart
 *
 * A qmaster still rebuilding its state would otherwise be flooded by every
 * execution host at once.
 */
#define DELAYED_FINISHED_JOB_REPORTING_INTERVAL 600

/**
 * @brief Drains the wakeup pipe of the SIGCHLD handler
 *
 * The commlib read thread calls this function when the read end of the pipe
 * is readable. Returning from it is enough to wake up the dispatcher: the read
 * thread then triggers the condition the dispatcher waits on, and the next
 * do_ck_to_do() reaps the finished children.
 *
 * @param fd the read end of the pipe
 * @param read_ready true if the pipe is readable
 * @param write_ready unused, the pipe is registered for reading only
 * @param user_data unused
 * @param err_val poll() error events of the fd; commlib unregisters the fd after them
 * @return CL_RETVAL_OK to keep the fd registered
 */
static int
execd_reap_wakeup_callback(int fd, bool read_ready, bool write_ready, void *user_data,
                           int err_val) {
   DENTER(TOP_LAYER);
   if (read_ready && err_val == 0) {
      char buffer[64];
      while (read(fd, buffer, sizeof(buffer)) > 0) {
         ;
      }
   }
   DRETURN(CL_RETVAL_OK);
}

/**
 * @brief Lets a SIGCHLD wake up the dispatcher right away
 *
 * Without a wakeup, the dispatcher notices a finished job only when its wait in
 * commlib times out, which happens about once a second. The wallclock of the job
 * then includes that delay. The SIGCHLD handler writes to a pipe instead, whose
 * read end is registered as an external fd with commlib.
 *
 * If the setup fails, the dispatcher keeps reaping on the timeout as before.
 *
 * @param handle the commlib handle of sge_execd
 */
static void
execd_setup_reap_wakeup(cl_com_handle_t *handle) {
   DENTER(TOP_LAYER);
   int fds[2];
   if (pipe(fds) != 0) {
      WARNING(MSG_EXECD_REAPWAKEUP_S, ocs_strerror(errno));
      DRETURN_VOID;
   }
   for (int fd : fds) {
      int flags = fcntl(fd, F_GETFL);
      if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
          fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
         WARNING(MSG_EXECD_REAPWAKEUP_S, ocs_strerror(errno));
         close(fds[0]);
         close(fds[1]);
         DRETURN_VOID;
      }
   }
   int cl_ret = cl_com_external_fd_register(handle, fds[0], execd_reap_wakeup_callback, CL_R_SELECT,
                                            nullptr);
   if (cl_ret != CL_RETVAL_OK) {
      WARNING(MSG_EXECD_REAPWAKEUP_S, ocs::comm::error_text(cl_ret));
      close(fds[0]);
      close(fds[1]);
      DRETURN_VOID;
   }
   sge_sig_handler_set_reap_wakeup_fd(fds[1]);
   DRETURN_VOID;
}

/** @brief The daemon's main loop: receive a message, act on it, repeat
 *
 * A lost or failed connection to qmaster makes execd reconnect. A message that GDI refused
 * (CL_RETVAL_READ_ERROR, e.g. an over-long sender name, CS-3224) does not: any client could send one, and
 * the connection to qmaster is fine. execd registers again every EXECD_MAX_RECONNECT_TIMEOUT seconds, and after
 * 1, 2, 4, 4 ... seconds while qmaster is still reading its spooled data and refuses it for now (CS-3522).
 *
 * @return the exit status the daemon should end with
 */
int sge_execd_process_messages() {
   DENTER(TOP_LAYER);

   monitoring_t monitor;
   bool terminate = false;
   bool do_reconnect = false;
   int ret = CL_RETVAL_UNKNOWN;
   uint64_t last_heard = 0;
   uint64_t last_alive_check = 0;
   uint64_t load_report_time = 0;
   uint64_t alive_check_interval = 0;
#if defined(OCS_WITH_OPENSSL)
   bool tls_security = ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_TLS);
   int certificate_lifetime = ocs::Bootstrap::get_cert_lifetime();
   if (tls_security) {
      INFO(MSG_TLS_CERT_LIFETIME_D, certificate_lifetime);
   }
   uint64_t certificate_check_interval = sge_gmt32_to_gmt64(certificate_lifetime / 20);
   uint64_t next_certificate_check = 0;
#endif
   bool munge_security = ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_MUNGE);

   sge_monitor_init(&monitor, "sge_execd_process_messages", NONE_EXT, EXECD_WARNING, EXECD_ERROR, nullptr);

   execd_setup_reap_wakeup(cl_com_get_handle(component_get_component_name(), 0));

   /* If we just started the execd we skip alive check */
   last_alive_check = sge_get_gmt64();
   last_heard = last_alive_check;

   /* calculate alive check interval based on load report time POS 1/2
    * If modified, please also change POS 2/2
    */
   load_report_time = sge_gmt32_to_gmt64(mconf_get_load_report_time());
   alive_check_interval    = sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_DELAY);
   if (load_report_time > sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_MIN_INTERVAL)) {
      alive_check_interval += load_report_time;
   } else {
      alive_check_interval += sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_MIN_INTERVAL);
   }

   while (!terminate) {
      ocs::execd_profiling_start_stop();
      PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

      uint64_t now = sge_get_gmt64();
      ocs::gdi::ClientServerBase::struct_msg_t msg{};
      ocs::ByteBuffer payload;
      sge_monitor_output(&monitor);

      ret = ocs::gdi::ClientServerBase::gdi_receive_message(msg.snd_name, &msg.snd_id, msg.snd_host,
                                                        &msg.tag, &payload, 0);
      if (ret == CL_RETVAL_OK) {
         int pack_ret = ocs::tom::try_init_buffer_from(&msg.buf, std::move(payload));
         if (pack_ret == PACK_SUCCESS) {
            // CS-3709: a message counts as coming from the qmaster only if it announces the qmaster
            // component name AND arrives from the current act_qmaster host. Deciding it from the
            // component name alone let any host that announced the name "qmaster" reach the
            // qmaster-only handlers (job delivery as root, signal, kill, ticket, get-conf, ...).
            // This host check holds in every security mode; in security_mode none and tls it is the
            // only barrier, in munge it additionally narrows the credential to admin/root.
            // The commlib has already verified msg.snd_host against the connection (CS-3224).
            const char *master_host = ocs::gdi::ClientBase::gdi_get_act_master_host(false);
            bool claims_qmaster = strcmp(msg.snd_name, to_cstr(QMASTER)) == 0;
            bool from_qmaster = claims_qmaster && master_host != nullptr &&
                                sge_hostcmp(msg.snd_host, master_host) == 0;
            bool authentication_ok = true;
            if (claims_qmaster && !from_qmaster) {
               // The cached act_qmaster host can be briefly stale right after a failover, so
               // re-read the act_qmaster file once (throttled to every 30 s inside the call) and
               // re-check before judging this a fake. If the sender is still not the master host, a
               // host that is not the qmaster announced the qmaster component name: in normal
               // operation this never happens, so it is a sound indication of an attempt to
               // impersonate the qmaster - logged as CRITICAL and dropped.
               master_host = ocs::gdi::ClientBase::gdi_get_act_master_host(true);
               from_qmaster = master_host != nullptr && sge_hostcmp(msg.snd_host, master_host) == 0;
               if (!from_qmaster) {
                  CRITICAL(MSG_EXECD_QMASTERNAMEFROMNONMASTER_SS, msg.snd_host,
                           master_host != nullptr ? master_host : "");
                  authentication_ok = false;
               }
            }
            // in case of Munge authentication check and optionally re-resolve the user
            if (authentication_ok && munge_security) {
               if (from_qmaster) {
                  // Message from qmaster? Check if it is coming from the admin user.
                  if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&msg.buf, true, false, false)) {
                     authentication_ok = false;
                  } else if (!ocs::gdi::ClientServerBase::auth_info_sender_is(&msg.buf, to_cstr(QMASTER), master_host)) {
                     // CS-3710: the Munge credential must also identify the qmaster on the master
                     // host, so the qmaster's own credential cannot be replayed by another sender.
                     CRITICAL(MSG_EXECD_QMASTERCREDMISMATCH_SS, msg.snd_host,
                              master_host != nullptr ? master_host : "");
                     authentication_ok = false;
                  }
               } else {
                  // Messages from non qmaster are pe-task start orders,
                  // re-resolve and check the user
                  // no need to re-resolve the supplementary groups - they are not used in starting tasks
                  if (!ocs::gdi::ClientServerBase::sge_gdi_reresolve_check_user(&msg.buf, false, true, false)) {
                     authentication_ok = false;
                  } else if (!ocs::gdi::ClientServerBase::auth_info_sender_host_is(&msg.buf, msg.snd_host)) {
                     // CS-3710: the credential's sender host must match the commlib-verified host the
                     // message arrived from (CS-3224), so a credential captured elsewhere cannot be
                     // replayed here. Only the host is bound, not the program name: a pe-task-start
                     // order can arrive from qrsh -inherit directly or be forwarded by the master
                     // execd through its "execd_handle" endpoint, whose endpoint name differs from the
                     // "execd" program name carried in the credential - but both legitimately originate
                     // on the connecting host.
                     CRITICAL(MSG_EXECD_PETASKCREDMISMATCH_SS, msg.snd_host, msg.snd_name);
                     authentication_ok = false;
                  }
               }
            }

            if (authentication_ok) {
               bool is_apb_used = false;
               sge_pack_buffer apb;
               ocs::gdi::ClientServerBase::ClientServerBaseTag atag = ocs::gdi::ClientServerBase::TAG_NONE;

               switch (msg.tag) {
                  case ocs::gdi::ClientServerBase::TAG_JOB_EXECUTION:
                     // Here we just store the job in the master job list or add a pe task to the job->ja_task->task_list.
                     // It will be executed later in do_ck_to_do() -> sge_start_jobs().
                     if (ocs::tom::try_init_buffer(&apb, 1024) == PACK_SUCCESS) {
                        do_job_exec(&msg, &apb, from_qmaster);
                        is_apb_used = true;
                        atag = msg.tag;
                     }
                  break;
                  case ocs::gdi::ClientServerBase::TAG_SLAVE_ALLOW:
                     // Here we store the job in the master job list.
                     // This allows us to start tasks of tightly integrated jobs later (being submitted via qrsh -inherit).
                     do_job_slave(&msg);
                  break;
                  case ocs::gdi::ClientServerBase::TAG_CHANGE_TICKET:
                     do_ticket(&msg);
                  break;
                  case ocs::gdi::ClientServerBase::TAG_ACK_REQUEST:
                     do_ack(&msg);
                  break;
                  case ocs::gdi::ClientServerBase::TAG_SIGQUEUE:
                  case ocs::gdi::ClientServerBase::TAG_SIGJOB:
                     if (ocs::tom::try_init_buffer(&apb, 1024) == PACK_SUCCESS) {
                        do_signal_queue(&msg, &apb);
                        is_apb_used = true;
                        atag = ocs::gdi::ClientServerBase::TAG_ACK_REQUEST;
                     }
                     break;
                  case ocs::gdi::ClientServerBase::TAG_RECONNECT_PREPARE:
                     do_reconnect_prepare(&msg);
                  break;
                  case ocs::gdi::ClientServerBase::TAG_KILL_EXECD:
                     do_kill_execd(&msg);
#if defined(SOLARIS)
                  if (sge_smf_used() == 1) {
                     /* We must stop, we don't care about current or next planned service state */
                     sge_smf_temporary_disable_instance();
                  }
#endif
                     break;
                  case ocs::gdi::ClientServerBase::TAG_GET_NEW_CONF:
                     do_get_new_conf(&msg);

                     /* calculate alive check interval based on load report time POS 2/2
                      * If modified, please also change POS 1/2
                      */
                     load_report_time = sge_gmt32_to_gmt64(mconf_get_load_report_time());
                     alive_check_interval    = sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_DELAY);
                     if (load_report_time > sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_MIN_INTERVAL)) {
                        alive_check_interval += load_report_time;
                     } else {
                        alive_check_interval += sge_gmt32_to_gmt64(SGE_EXECD_ALIVE_CHECK_MIN_INTERVAL);
                     }
                     break;
                  case ocs::gdi::ClientServerBase::TAG_FULL_LOAD_REPORT:
                     execd_trash_load_report();
                     sge_set_flush_lr_flag(true);
                     break;
                  default:
                     DPRINTF("***** UNKNOWN TAG TYPE %d\n", msg.tag);
               }
               last_heard = now;
               ocs::tom::clear_buffer(&(msg.buf));
               if (is_apb_used) {
                  if (ocs::tom::buffer_filled(&apb)) {
                     ocs::gdi::ClientServerBase::gdi_send_message_pb(0, msg.snd_name, msg.snd_id, msg.snd_host, atag, &apb, nullptr);
                  }
                  ocs::tom::clear_buffer(&apb);
               }
            }
         }
      } else {
         switch (ret) {
            case CL_RETVAL_CONNECTION_NOT_FOUND:  /* we lost connection to qmaster */
            case CL_RETVAL_CONNECT_ERROR:         /* or we can't connect */
               do_reconnect = true;
               break;
            case CL_RETVAL_NO_MESSAGE:
            case CL_RETVAL_SYNC_RECEIVE_TIMEOUT:
               break;
            case CL_RETVAL_READ_ERROR:
               // a message GDI refused, the commlib receive never returns this code; dropped, no reconnect
               // (CS-3224)
               break;
            default:
               do_reconnect = true;
               break;
         }
         // @todo doesn't sge_execd use the multithreaded commlib? Why then call cl_commlib_trigger?
         //       to wait for the next message to arrive?
         //       better use synchron 1 on the gdi_receive_message above?
         cl_commlib_trigger(cl_com_get_handle(component_get_component_name(), 0), 1);
      }

      if (ocs::gdi::ClientBase::sge_get_com_error_flag(EXECD, ocs::gdi::SGE_COM_WAS_COMMUNICATION_ERROR, false)) {
         do_reconnect = true;
      }

      if (do_reconnect) {
         /*
          * we are not connected, reconnect and register at qmaster ...
          */
         if (cl_com_get_handle(to_cstr(EXECD), 1) == nullptr) {
            terminate = true; /* if we don't have a handle, we must leave
                               * because execd_register will create a new one.
                               * This error would be really strange, because
                               * if this happens, the local socket was destroyed.
                               */
            ret = CL_RETVAL_HANDLE_NOT_FOUND;
         }

         /*
          * trigger re-read of act_qmaster_file
          */
         if (!terminate) {
            static uint64_t last_qmaster_file_read = 0;
            // seconds until the next registration while qmaster is still starting up, 0 otherwise (CS-3522)
            static int starting_pause = 0;

            /* fix system clock moved back situation */
            if (last_qmaster_file_read > now) {
               last_qmaster_file_read = 0;
            }

            const int reconnect_interval = starting_pause > 0 ? starting_pause : EXECD_MAX_RECONNECT_TIMEOUT;
            if (now - last_qmaster_file_read >= sge_gmt32_to_gmt64(reconnect_interval)) {
               /* re-read act_qmaster file (max. every EXECD_MAX_RECONNECT_TIMEOUT seconds, every few seconds
                * while qmaster is still starting up) */
               DPRINTF("re-read actual qmaster file\n");
               last_qmaster_file_read = now;

               /* Try to re-register at qmaster */
               const int register_ret = sge_execd_register_at_qmaster(true);
               if (register_ret == EXECD_REGISTER_QMASTER_STARTING) {
                  // qmaster is running but still reading its spooled data: register again soon, 1, 2, 4, 4 ... s
                  starting_pause = starting_pause == 0 ? 1 : std::min(starting_pause * 2,
                                                                      EXECD_REGISTER_STARTING_MAX_PAUSE);
               } else {
                  starting_pause = 0;
               }
               if (register_ret == 0) {
                  do_reconnect = false;    /* we are reconnected */
                  last_heard = sge_get_gmt64();
                  ocs::gdi::ClientBase::sge_get_com_error_flag(EXECD, ocs::gdi::SGE_COM_WAS_COMMUNICATION_ERROR, true);
                  ocs::gdi::ClientBase::sge_get_com_error_flag(EXECD, ocs::gdi::SGE_COM_ACCESS_DENIED, true);

                  // Check if we have to delay job reporting. This is the case if there are running qsub -sync jobs
                  bool delay_job_reporting = false;
                  const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
                  for (const auto job : master_job_list) {
                     uint32_t sync_options = job.get<JB_sync_options>();
                     if (sync_options != SYNC_NO) {
                        delay_job_reporting = true;
                        break;
                     }
                  }

                  // Delay the job reporting
                  // This will be reset after the completion of the DELAYED_FINISHED_JOB_REPORTING_INTERVAL elapsed
                  if (delay_job_reporting) {
                     sge_set_qmrestart_time(now);
                     sge_set_delay_job_reports_flag(delay_job_reporting);
                     INFO(SFNMAX, MSG_EXECD_ENABLEDELEAYDJOBREPORTING);
                  }

                  /* after a reconnect, we want to send a full load report - immediately */
                  execd_trash_load_report();
                  sge_set_flush_lr_flag(true);
               } /* else we are still not connected!!! */
            }
         }
      } else {
         /*
          * we are connected - test connection
          */
         if (!terminate) {

            /* fix system clock moved back situation and do test in any case */
            if (last_alive_check > now) {
               last_alive_check = 0;
            }
            if (last_heard > now) {
               last_heard = 0;
            }

            if (sge_get_delay_job_reports_flag() &&
                now - sge_get_qmrestart_time() >= sge_gmt32_to_gmt64(DELAYED_FINISHED_JOB_REPORTING_INTERVAL)) {
                  sge_set_delay_job_reports_flag(false);
                  sge_set_qmrestart_time(0);
                  INFO(SFNMAX, MSG_EXECD_DISABLEDELEAYDJOBREPORTING);
            }

            if (now - last_alive_check >= alive_check_interval) {
               /* set new last_alive_check time */
               last_alive_check = now;

               /*
                * last message was sent before alive_check_interval seconds
                */
               if (now - last_heard > alive_check_interval) {
                  int ret_val = CL_RETVAL_OK;
                  const char* master_host = ocs::gdi::ClientBase::gdi_get_act_master_host(false);
                  cl_com_handle_t* handle = cl_com_get_handle(to_cstr(EXECD),1);
                  std::unique_ptr<ocs::comm::StatusInfo> ep_status;

                  /*
                   * qmaster file has not changed, check the endpoint status
                   */
                  ret_val = cl_commlib_get_endpoint_status(handle,
                                                           (char*)master_host, to_cstr(QMASTER), 1,
                                                           ep_status);
                  ep_status.reset();
                  if (ret_val != CL_RETVAL_OK) {
                     /* There was an error, close connection and trigger reconnect */
                     cl_commlib_close_connection(handle, (char*)master_host, to_cstr(QMASTER), 1, false);
                     do_reconnect = true;
                  }
               }
            }
         }
      }

      if (ocs::gdi::ClientBase::sge_get_com_error_flag(EXECD, ocs::gdi::SGE_COM_ACCESS_DENIED, false)) {
         /* we have to reconnect when the problem is fixed */
         do_reconnect = true;
         /* we do not expect that the problem is fast to fix */
         sleep(EXECD_MAX_RECONNECT_TIMEOUT);
      } else if (ocs::gdi::ClientBase::sge_get_com_error_flag(EXECD, ocs::gdi::SGE_COM_ENDPOINT_NOT_UNIQUE, false)) {
         terminate = true; /* leave sge_execd_process_messages */
         ret = ocs::gdi::SGE_COM_ENDPOINT_NOT_UNIQUE;
      }


      /* do cyclic stuff */
      if (!terminate) {
#if defined(OCS_WITH_OPENSSL)
         if (tls_security) {
            if (next_certificate_check < now) {
               next_certificate_check = now + certificate_check_interval;
               // renew certificates if required
               cl_com_handle_t *handle = cl_com_get_handle(to_cstr(EXECD), 1);
               bool was_renewed = false;
               std::string error;
               if (cl_commlib_check_refresh_server_context(handle, was_renewed, error) == CL_RETVAL_OK) {
                  if (was_renewed) {
                     INFO(SFNMAX, MSG_TLS_CERTIFICATE_RENEWED);
                  }
               } else {
                  ERROR(MSG_TLS_CERT_RENEWAL_FAILED_S, error.c_str());
               }
            }
         }
#endif

         int to_do_return_value = do_ck_to_do(do_reconnect);
         if (to_do_return_value == 1) {
            terminate = true;
            ret = 0;
         } else if (to_do_return_value == 2) {
            do_reconnect = true;
         }
      }

      PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);
      ocs::execd_profiling_output();
   }
   sge_monitor_free(&monitor);

   DRETURN(ret);
}
