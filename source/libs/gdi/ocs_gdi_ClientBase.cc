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
 * @brief Setting up and tearing down a GDI client connection
 */

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>

#include <unistd.h>

#include "uti/ocs_Bootstrap.h"

#if defined(SOLARIS64) || defined(SOLARISAMD64)
#  include <stropts.h>
#  include <termio.h>
#endif

#include "comm/cl_commlib.h"

#include "uti/ocs_Munge.h"
#include "uti/msg_utilib.h"
#include "msg_common.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_security.h"
#include "uti/sge_string.h"
#include "uti/sge_stdio.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_time.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_mtutil.h"
#include "uti/sge.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_startup_progress.h"

#include "lock.h"

#include "gdi/ocs_gdi_ClientBase.h"
#include "gdi/ocs_gdi_ClientServerBase.h"
#include "gdi/sge_gdi_data.h"
#include "gdi/msg_gdilib.h"

#include "sgeobj/sge_object.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/msg_tom.h"
#include "tom/ocs_PackBuffer.h"


static void gdi_default_exit_func(int i) {
   cl_com_cleanup_commlib();
   component_ts0_destroy();
}

/************* COMMLIB HANDLERS from sge_any_request ************************/

/* setup a communication error callback and mutex for it */
static pthread_mutex_t general_communication_error_mutex = PTHREAD_MUTEX_INITIALIZER;


/* local static struct to store communication errors. The boolean
 * values com_access_denied and com_endpoint_not_unique will never be
 * restored to false again
 */
/**
 * @brief Communication errors remembered until someone asks about them
 *
 * The commlib reports errors as they happen, but a client usually only checks
 * afterwards. The flags here stay set until `sge_get_com_error_flag()` reads them
 * with `reset_error_flag`.
 *
 * The counters and timestamps exist so that repeated "access denied" and
 * "endpoint not unique" errors are only logged once per period rather than on
 * every retry.
 *
 * @todo the counter/timeout pairs are a workaround for BT 6350264 / IZ 1893
 */
struct sge_gdi_com_error_t {
   int com_error;                       ///< the current commlib error
   bool com_was_error;                  ///< some error occurred, other than access denied or endpoint not unique
   int com_last_error;                  ///< the last error that was logged
   bool com_access_denied;              ///< the commlib reported `CL_RETVAL_ACCESS_DENIED`
   int com_access_denied_counter;       ///< how often, within the current period
   time_t com_access_denied_time;       ///< when the current period started
   bool com_endpoint_not_unique;        ///< the commlib reported `CL_RETVAL_ENDPOINT_NOT_UNIQUE`
   int com_endpoint_not_unique_counter; ///< how often, within the current period
   time_t com_endpoint_not_unique_time; ///< when the current period started
};

static sge_gdi_com_error_t sge_gdi_communication_error = {CL_RETVAL_OK,
                                                          false,
                                                          CL_RETVAL_OK,
                                                          false, 0, 0,
                                                          false, 0, 0};

/**
 * @brief Callback for communication errors
 *
 * This function is used by cl_com_set_error_func() to set the default
 * application error function for communication errors. On important
 * communication errors the communication lib will call this function
 * with a corresponding error number (within application context).
 *
 * This function should never block. Treat it as a kind of signal handler.
 *
 * The error entry and its texts are owned and freed by the commlib.
 *
 * @param commlib_error the error the commlib reports (error number, type, info text, already logged flag);
 *                      nullptr is ignored
 *
 * @note MT-NOTE: general_communication_error() is MT safe
 *       (static struct variable "sge_gdi_communication_error" is used)
 *
 * @see `sge_get_com_error_flag()`
 */
void
ocs::gdi::ClientBase::general_communication_error(const cl_application_error_list_elem_t *commlib_error) {
   DENTER(GDI_LAYER);
   if (commlib_error != nullptr) {
      struct timeval now{};
      unsigned long time_diff;

      ocs::uti::ScopedMutex error_lock("general_communication_error_mutex", &general_communication_error_mutex);

      /* save the communication error to react later */
      sge_gdi_communication_error.com_error = commlib_error->cl_error;

      switch (commlib_error->cl_error) {
         case CL_RETVAL_OK: {
            break;
         }
         case CL_RETVAL_ACCESS_DENIED: {
            if (!sge_gdi_communication_error.com_access_denied) {
               /* counts access denied errors (TODO: workaround for BT: 6350264, IZ: 1893) */
               /* increment counter only once per second and allow max CL_DEFINE_READ_TIMEOUT + 2 access denied */
               gettimeofday(&now, nullptr);
               if ((now.tv_sec - sge_gdi_communication_error.com_access_denied_time) > (3 * CL_DEFINE_READ_TIMEOUT)) {
                  sge_gdi_communication_error.com_access_denied_time = 0;
                  sge_gdi_communication_error.com_access_denied_counter = 0;
               }

               if (sge_gdi_communication_error.com_access_denied_time < now.tv_sec) {
                  if (sge_gdi_communication_error.com_access_denied_time == 0) {
                     time_diff = 1;
                  } else {
                     time_diff = now.tv_sec - sge_gdi_communication_error.com_access_denied_time;
                  }
                  sge_gdi_communication_error.com_access_denied_counter += time_diff;
                  if (sge_gdi_communication_error.com_access_denied_counter > (2 * CL_DEFINE_READ_TIMEOUT)) {
                     sge_gdi_communication_error.com_access_denied = true;
                  }
                  sge_gdi_communication_error.com_access_denied_time = now.tv_sec;
               }
            }
            break;
         }
         case CL_RETVAL_SERVICE_NOT_READY: {
            /* qmaster refused the connection for now, it is still reading its spooled data (CS-3522): transient,
             * so it does not count as access denied; a daemon reconnects, a GDI request is sent again. Whether a
             * request was refused is decided by the serial of the connection it was queued on, not here: this
             * callback runs in whichever thread calls into the commlib next, see connection_refused_not_ready() */
            sge_gdi_communication_error.com_was_error = true;
            break;
         }
         case CL_RETVAL_ENDPOINT_NOT_UNIQUE: {
            if (!sge_gdi_communication_error.com_endpoint_not_unique) {
               /* counts endpoint not unique errors (TODO: workaround for BT: 6350264, IZ: 1893) */
               /* increment counter only once per second and allow max CL_DEFINE_READ_TIMEOUT + 2 endpoint not unique */
               DPRINTF("got endpint not unique");
               gettimeofday(&now, nullptr);
               if ((now.tv_sec - sge_gdi_communication_error.com_endpoint_not_unique_time) >
                   (3 * CL_DEFINE_READ_TIMEOUT)) {
                  sge_gdi_communication_error.com_endpoint_not_unique_time = 0;
                  sge_gdi_communication_error.com_endpoint_not_unique_counter = 0;
               }

               if (sge_gdi_communication_error.com_endpoint_not_unique_time < now.tv_sec) {
                  if (sge_gdi_communication_error.com_endpoint_not_unique_time == 0) {
                     time_diff = 1;
                  } else {
                     time_diff = now.tv_sec - sge_gdi_communication_error.com_endpoint_not_unique_time;
                  }
                  sge_gdi_communication_error.com_endpoint_not_unique_counter += time_diff;
                  if (sge_gdi_communication_error.com_endpoint_not_unique_counter > (2 * CL_DEFINE_READ_TIMEOUT)) {
                     sge_gdi_communication_error.com_endpoint_not_unique = true;
                  }
                  sge_gdi_communication_error.com_endpoint_not_unique_time = now.tv_sec;
               }
            }
            break;
         }
         default: {
            sge_gdi_communication_error.com_was_error = true;
            break;
         }
      }


      /*
       * now log the error if not already reported the
       * least CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT seconds
       */
      if (!commlib_error->cl_already_logged &&
          sge_gdi_communication_error.com_last_error != sge_gdi_communication_error.com_error) {

         /*  never log the same messages again and again (commlib
          *  will erase cl_already_logged flag every CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT
          *  seconds (30 seconds), so we have to save the last one!
          */
         sge_gdi_communication_error.com_last_error = sge_gdi_communication_error.com_error;

         switch (commlib_error->cl_err_type) {
            case CL_LOG_ERROR: {
               if (!commlib_error->cl_info.empty()) {
                  ERROR(MSG_GDI_GENERAL_COM_ERROR_SS, ocs::comm::error_text(commlib_error->cl_error),
                        commlib_error->cl_info.c_str());
               } else {
                  ERROR(MSG_GDI_GENERAL_COM_ERROR_S, ocs::comm::error_text(commlib_error->cl_error));
               }
               break;
            }
            case CL_LOG_WARNING: {
               if (!commlib_error->cl_info.empty()) {
                  WARNING(MSG_GDI_GENERAL_COM_ERROR_SS, ocs::comm::error_text(commlib_error->cl_error),
                          commlib_error->cl_info.c_str());
               } else {
                  WARNING(MSG_GDI_GENERAL_COM_ERROR_S, ocs::comm::error_text(commlib_error->cl_error));
               }
               break;
            }
            case CL_LOG_INFO: {
               if (!commlib_error->cl_info.empty()) {
                  INFO(MSG_GDI_GENERAL_COM_ERROR_SS, ocs::comm::error_text(commlib_error->cl_error),
                       commlib_error->cl_info.c_str());
               } else {
                  INFO(MSG_GDI_GENERAL_COM_ERROR_S, ocs::comm::error_text(commlib_error->cl_error));
               }
               break;
            }
            case CL_LOG_DEBUG: {
               if (!commlib_error->cl_info.empty()) {
                  DEBUG(MSG_GDI_GENERAL_COM_ERROR_SS, ocs::comm::error_text(commlib_error->cl_error),
                        commlib_error->cl_info.c_str());
               } else {
                  DEBUG(MSG_GDI_GENERAL_COM_ERROR_S, ocs::comm::error_text(commlib_error->cl_error));
               }
               break;
            }
            case CL_LOG_OFF: {
               break;
            }
         }
      }
      error_lock.unlock();
   }
   DRETURN_VOID;
}

/**
 * @brief Ask whether a particular communication error has occurred
 *
 * Returns the error flag that #general_communication_error recorded for the given error type.
 *
 * @param progid the component asking; qmaster and execd never report SGE_COM_ENDPOINT_NOT_UNIQUE
 * @param error_type which error to ask about
 * @param reset_error_flag true to clear the flag while reading it
 * @return true when that error has occurred since it was last cleared
 *
 * @note MT-NOTE: sge_get_com_error_flag() is MT safe
 *
 * @see #general_communication_error
 */
bool ocs::gdi::ClientBase::sge_get_com_error_flag(uint32_t progid, sge_gdi_stored_com_error_t error_type, bool reset_error_flag) {
   DENTER(GDI_LAYER);
   bool ret_val = false;
   ocs::uti::ScopedMutex error_lock("general_communication_error_mutex", &general_communication_error_mutex);

   /*
    * never add a default case for that switch, because of compiler warnings
    * for un-"cased" values
    */

   /* TODO: remove component_get_component_id()/progid cases for QMASTER and EXECD after BT: 6350264, IZ: 1893 is fixed */
   switch (error_type) {
      case SGE_COM_ACCESS_DENIED: {
         ret_val = sge_gdi_communication_error.com_access_denied;
         if (reset_error_flag) {
            sge_gdi_communication_error.com_access_denied = false;
         }
         break;
      }
      case SGE_COM_ENDPOINT_NOT_UNIQUE: {
         if (progid == QMASTER || progid == EXECD) {
            ret_val = false;
         } else {
            ret_val = sge_gdi_communication_error.com_endpoint_not_unique;
         }
         if (reset_error_flag) {
            sge_gdi_communication_error.com_endpoint_not_unique = false;
         }
         break;
      }
      case SGE_COM_WAS_COMMUNICATION_ERROR: {
         ret_val = sge_gdi_communication_error.com_was_error;
         if (reset_error_flag) {
            sge_gdi_communication_error.com_was_error = false;  /* reset error flag */
         }
      }
   }
   error_lock.unlock();
   DRETURN(ret_val);
}

/**
 * @brief Did qmaster refuse exactly this connection of this component's commlib handle for now? (CS-3522)
 *
 * qmaster refuses clients with "service not ready" while it is still reading its spooled data. The caller passes
 * the serial of the connection its message was queued on, as the send returned it; refusals of other connections,
 * also those of other threads sharing the handle, are not reported, see cl_com_connection_refused_not_ready().
 *
 * @param connection_serial the serial of the connection, 0 when unknown
 * @param[out] reason receives the reason qmaster gave with the refusal, may be nullptr
 * @return true when exactly this connection was refused; false when it was not, when the serial is unknown and
 *         when the component has no commlib handle (any more)
 *
 * @note MT-NOTE: connection_refused_not_ready() is MT safe
 */
bool ocs::gdi::ClientBase::connection_refused_not_ready(const uint64_t connection_serial, std::string *reason) {
   DENTER(GDI_LAYER);
   const bool ret = cl_com_connection_refused_not_ready(cl_com_get_handle(component_get_component_name(), 0),
                                                        connection_serial, reason);
   DRETURN(ret);
}

/**
 * @brief Refuse the takeover of a stalled qmaster and exit (CS-3623)
 *
 * For a qmaster that sge_shadowd started to take over from a qmaster whose startup stood still, when the
 * takeover cannot be verified. The lock file the shadowd created before it started this qmaster is released, so
 * that a shadowd can try again later; the working directory is not the spool directory yet.
 *
 * @param master the host act_qmaster names, "" if it cannot be read
 * @param stalled_counter the counter the shadowd found standing
 */
static void
ocs_gdi_refuse_stalled_takeover(const char *master, const uint64_t stalled_counter) {
   DENTER(TOP_LAYER);

   CRITICAL(MSG_GDI_TAKEOVER_STALLED_REFUSED_SU, master, stalled_counter);
   if (const char *spool_dir = ocs::Bootstrap::get_qmaster_spool_dir(); spool_dir != nullptr) {
      unlink((std::string(spool_dir) + "/" + QMASTER_LOCK_FILE).c_str());
   }
   sge_exit(1);
   DRETURN_VOID;
}

/**
 * @brief Register this component with the commlib
 *
 * For the testsuite, a qmaster started with `SGE_TEST_SOCKET_BIND` waits after it created its listening handle,
 * before it reads its spooled data: 60 seconds, or as many as `SGE_TEST_SOCKET_BIND_TIME` says (CS-3522).
 *
 * A qmaster exits if the qmaster that act_qmaster names on another host still answers, unless sge_shadowd started
 * it to take over from a qmaster whose startup stood still and that qmaster still reports the counter the shadowd
 * found, in a takeable phase (#OCS_SHADOWD_STALLED_COUNTER_ENV, CS-3623). Started that way, it exits also when the
 * other qmaster cannot be asked, and releases the lock file the shadowd created, so that it can try again later.
 *
 * @param[out] answer_list receives the reason on failure
 * @return CL_RETVAL_OK on success
 */
int ocs::gdi::ClientBase::prepare_enroll(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   cl_host_resolve_method_t resolve_method = CL_SHORT;
   cl_framework_t communication_framework = CL_CT_TCP;
   const char *default_domain = nullptr;
   int me_who = component_get_component_id();
   int cl_ret = CL_RETVAL_OK;

   /* context setup is complete => setup the commlib
   **
   ** there is a problem in qsub if it is used with CL_RW_THREAD, the signaling in qsub -sync
   ** makes qsub hang
   */

   if (!cl_com_setup_commlib_complete()) {
      // the commlib writes its debug messages into the debug trace (CS-3534), SGE_DEBUG_LEVEL selects them
      switch (me_who) {
         case QMASTER:
         case DRMAA:
         case SCHEDD:
         case EXECD:
            INFO(SFNMAX, MSG_GDI_MULTI_THREADED_STARTUP);
            cl_ret = cl_com_setup_commlib(CL_RW_THREAD);
            break;
         default:
            INFO(SFNMAX, MSG_GDI_SINGLE_THREADED_STARTUP);
            cl_ret = cl_com_setup_commlib(CL_NO_THREAD);
            /*
            ** verbose logging is switched on by default
            */
            log_state_set_log_verbose(1);
      }

      if (cl_ret != CL_RETVAL_OK) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 "cl_com_setup_commlib failed: %s", ocs::comm::error_text(cl_ret));
         DRETURN(cl_ret);
      }
   }

   /* set the alias file */
   cl_ret = cl_com_set_alias_file(bootstrap_get_alias_file());
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "cl_com_set_alias_file failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   /* setup the resolve method */

   if (!Bootstrap::get_ignore_fqdn()) {
      resolve_method = CL_LONG;
   }
   const char *help = Bootstrap::get_default_domain();
   if (help != nullptr) {
      if (SGE_STRCASECMP(help, NONE_STR) != 0) {
         default_domain = help;
      }
   }

   cl_ret = ocs::comm::HostResolve::set_method(resolve_method, (char *) default_domain);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "HostResolve::set_method failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   /* hand the communication_params of the bootstrap file to the commlib - both relax a
      check on incoming connections and are off unless an administrator asked for them */
   cl_ret = cl_commlib_set_address_from_hostname(Bootstrap::get_address_from_hostname());
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "cl_commlib_set_address_from_hostname failed: %s",
                              ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   cl_ret = cl_commlib_set_global_param(CL_COMMLIB_TRUST_CLIENT_HOSTNAME,
                                        Bootstrap::get_trust_client_hostname());
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "cl_commlib_set_global_param failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   // the times of the host name cache, unset ones keep the defaults of the commlib; times
   // which do not fit together are reported, but a daemon starts with the defaults anyway
   int cache_life_time = Bootstrap::get_host_cache_life_time();
   int cache_update_time = Bootstrap::get_host_cache_update_time();
   int cache_reresolve_time = Bootstrap::get_host_cache_reresolve_time();
   if (cache_life_time != 0 || cache_update_time != 0 || cache_reresolve_time != 0) {
      cl_ret = cl_com_set_host_list_times(cache_life_time, cache_update_time, cache_reresolve_time);
      if (cl_ret == CL_RETVAL_PARAMS) {
         WARNING(MSG_UTI_HOSTCACHETIMESNOTFIT_III, cache_life_time, cache_update_time,
                 cache_reresolve_time);
      } else if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 "cl_com_set_host_list_times failed: %s",
                                 ocs::comm::error_text(cl_ret));
         DRETURN(cl_ret);
      }
   }

   /*
   ** reresolve qualified hostname with use of host aliases
   ** (corresponds to reresolve_me_qualified_hostname)
   */
   cl_ret = reresolve_qualified_hostname();
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_WARNING,
                              "reresolve hostname failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   cl_ret = cl_com_set_error_func(general_communication_error);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "cl_com_set_error_func failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   cl_ret = cl_com_set_tag_name_func(ocs::gdi::ClientServerBase::to_string);
   if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "cl_com_set_tag_name_func failed: %s", ocs::comm::error_text(cl_ret));
      DRETURN(cl_ret);
   }

   if (Bootstrap::has_security_mode(Bootstrap::BS_SEC_MODE_MUNGE)) {
#if defined (OCS_WITH_MUNGE)
      if (!ocs::uti::Munge::is_initialized()) {
         std::string error;
         if (!ocs::uti::Munge::initialize(error)) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_GDI_MUNGE_INIT_FAILED_S, error.c_str());
            DRETURN(CL_RETVAL_UNKNOWN);
         }
      }
#else
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              SFNMAX, MSG_GDI_BUILT_WITHOUT_MUNGE);
      DRETURN(CL_RETVAL_UNKNOWN);
#endif
   }

   bool is_server = me_who == QMASTER || me_who == EXECD;

   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
   if (handle == nullptr) {
      /* handle does not exist, create one */
      const char *master = gdi_get_act_master_host(true);
      const char *qualified_hostname = component_get_qualified_hostname();
      uint32_t sge_qmaster_port = bootstrap_get_sge_qmaster_port();
      uint32_t sge_execd_port = bootstrap_get_sge_execd_port();
      int my_component_id = 0; /* 1 for daemons, 0=automatical for clients */

      if (master == nullptr && !(me_who == QMASTER)) {
         DRETURN(CL_RETVAL_UNKNOWN);
      }

      // TLS encryption mode
      if (Bootstrap::has_security_mode(Bootstrap::BS_SEC_MODE_TLS)) {
         communication_framework = CL_CT_SSL_TLS;
#if defined(OCS_WITH_OPENSSL)
         // sge_qmaster is not really a client, BUT in case master (from act_qmaster file) != qualified_hostname
         // it checks if there is a qmaster running on the other host - that's what it is using the client connection for
         uint32_t local_port{0};
         if (is_server) {
            if (me_who == QMASTER || me_who == EXECD) {
               local_port = sge_qmaster_port;
            }
         }
         bool needs_client = me_who != QMASTER;
         cl_ret = gdi_setup_tls_config(needs_client, is_server, answer_list, qualified_hostname,
                                       local_port, master, sge_qmaster_port, to_cstr(QMASTER));
         if (cl_ret != CL_RETVAL_OK) {
            DRETURN(cl_ret);
         }
#else
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, SFNMAX, MSG_SSL_NOT_BUILT_IN);
#endif
      }

      if (me_who == QMASTER || me_who == EXECD || me_who == SCHEDD || me_who == SHADOWD) {
         my_component_id = 1;
      }

      switch (me_who) {
         case EXECD:
            /* add qmaster as known endpoint */
            DPRINTF("re-read actual qmaster file (prepare_enroll)\n");
            cl_com_append_known_endpoint_from_name((char *) master,
                                                   to_cstr(QMASTER),
                                                   1,
                                                   (int)sge_qmaster_port,
                                                   CL_CM_AC_DISABLED,
                                                   true);
            handle = cl_com_create_handle(&cl_ret,
                                          communication_framework,
                                          CL_CM_CT_MESSAGE,
                                          is_server,
                                          (int)sge_execd_port,
                                          CL_TCP_DEFAULT,
                                          (char *) component_get_component_name(),
                                          my_component_id,
                                          1,
                                          0);
            cl_com_set_auto_close_mode(handle, CL_CM_AC_ENABLED);
            // sge_qmaster sets the host to unknown at once only when it has processed the CCM of
            // a stopped sge_execd, so wait for its CCRM even after SIGTERM (CS-3496)
            cl_com_set_wait_for_ccrm_ignored_timeouts(handle, true);
            if (handle == nullptr) {
               if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
                  ERROR(MSG_GDI_CANT_GET_COM_HANDLE_SSUUS, qualified_hostname, component_get_component_name(),
                        static_cast<uint32_t>(my_component_id), sge_execd_port, ocs::comm::error_text(cl_ret));
               }
            }
            break;

         case QMASTER:
            cl_com_append_known_endpoint_from_name((char *) master,
                                                   to_cstr(QMASTER),
                                                   1,
                                                   (int)sge_qmaster_port,
                                                   CL_CM_AC_DISABLED,
                                                   true);

            /* qmaster listens at once and does not delay it until it has read its spooled data: sge_shadowd
             * and a second sge_qmaster take the master over only when the running one does not answer a status
             * request, and a qmaster still starting up must answer it. Clients that would have to wait for the
             * data are refused while qmaster starts up instead, see ocs_qmaster_admit_endpoint() (CS-3522). */
            cl_commlib_set_global_param(CL_COMMLIB_DELAYED_LISTEN, false);
            handle = cl_com_create_handle(&cl_ret,
                                          communication_framework,
                                          CL_CM_CT_MESSAGE, /* message based tcp communication */
                                          is_server,
                                          (int)sge_qmaster_port, /* create service on qmaster port */
                                          CL_TCP_DEFAULT,   /* use standard connect mode */
                                          (char *) component_get_component_name(),
                                          my_component_id,  /* this endpoint is called "qmaster"
                                                               and has id 1 */
                                          1,
                                          0); /* select timeout is set to 1 second 0 usec */
            if (handle == nullptr) {
               if (cl_ret != CL_RETVAL_OK && cl_ret != gdi_data_get_last_commlib_error()) {
                  ERROR(MSG_GDI_CANT_GET_COM_HANDLE_SSUUS, qualified_hostname, component_get_component_name(),
                        static_cast<uint32_t>(my_component_id), sge_qmaster_port, ocs::comm::error_text(cl_ret));
               }
            } else {
               char act_resolved_qmaster_name[CL_MAXHOSTNAMELEN];
               cl_com_set_synchron_receive_timeout(handle, 5);
               master = gdi_get_act_master_host(true);

               if (master != nullptr) {
                  /* check a running qmaster on different host */
                  if (getuniquehostname(master, act_resolved_qmaster_name, 0) == CL_RETVAL_OK &&
                      sge_hostcmp(act_resolved_qmaster_name, qualified_hostname) != 0) {

                     DPRINTF("act_qmaster file contains host " SFQ " which doesn't match local host name " SFQ "\n",
                             master, qualified_hostname);

                     cl_com_set_error_func(nullptr);

                     unsigned long application_status = 0;
                     std::string info;
                     int alive_back = ocs::gdi::ClientBase::gdi_is_alive(answer_list, nullptr, &application_status,
                                                                        &info);

                     cl_ret = cl_com_set_error_func(general_communication_error);
                     if (cl_ret != CL_RETVAL_OK) {
                        ERROR(SFNMAX, ocs::comm::error_text(cl_ret));
                     }

                     // sge_shadowd takes over a qmaster that still answers only if its startup stood still; the
                     // takeover goes on only if the counter still stands where the shadowd found it. When in
                     // doubt - no answer, another status, another counter - no takeover (CS-3623)
                     if (uint64_t stalled_counter = 0; ocs_startup_progress_takeover_counter(&stalled_counter)) {
                        if (alive_back == CL_RETVAL_OK &&
                            ocs_startup_progress_may_take_over(application_status, info.c_str(), &stalled_counter)) {
                           WARNING(MSG_GDI_TAKEOVER_STALLED_MASTER_SU, master, stalled_counter);
                        } else {
                           ocs_gdi_refuse_stalled_takeover(master, stalled_counter);
                        }
                     } else if (alive_back == CL_RETVAL_OK && getenv("SGE_TEST_HEARTBEAT_TIMEOUT") == nullptr) {
                        CRITICAL(MSG_GDI_MASTER_ON_HOST_X_RUNINNG_TERMINATE_S, master);
                        /* TODO: remove !!! */
                        sge_exit(1);
                     } else {
                        DPRINTF("qmaster on host " SFQ " is down\n", master);
                     }
                  } else if (uint64_t stalled_counter = 0; ocs_startup_progress_takeover_counter(&stalled_counter)) {
                     // started to take over, but the host cannot be resolved or is this one: no takeover (CS-3623)
                     ocs_gdi_refuse_stalled_takeover(master, stalled_counter);
                  } else {
                     DPRINTF("act_qmaster file contains local host name\n");
                  }
               } else if (uint64_t stalled_counter = 0; ocs_startup_progress_takeover_counter(&stalled_counter)) {
                  // started to take over, but act_qmaster cannot be read: no takeover (CS-3623)
                  ocs_gdi_refuse_stalled_takeover("", stalled_counter);
               } else {
                  DPRINTF("skipping qmaster alive check because act_qmaster is not availabe\n");
               }
            }
            break;

         default:
            /* this is for "normal" gdi clients of qmaster */
            DPRINTF("creating %s GDI handle\n", component_get_component_name());
            handle = cl_com_create_handle(&cl_ret, communication_framework, CL_CM_CT_MESSAGE, is_server,
                                          (int)sge_qmaster_port, CL_TCP_DEFAULT,
                                          (char *) component_get_component_name(), my_component_id, 1, 0);
            if (handle == nullptr) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_GDI_CANT_CONNECT_HANDLE_SSUUS, component_get_qualified_hostname(),
                                       component_get_component_name(), static_cast<uint32_t>(my_component_id),
                                       sge_qmaster_port, ocs::comm::error_text(cl_ret));
            } else {
               // sge_qmaster deletes the messages of a closed connection which its listener has received but not
               // yet taken, e.g. the exit message of an event client. It answers the connection close message only
               // when it has taken them all, so wait for the answer even after SIGINT or SIGTERM, at most a few
               // seconds, otherwise a message sent last may get lost (CS-3158)
               cl_com_set_wait_for_ccrm_ignored_timeouts(handle, true);
            }
            break;
      }
      gdi_data_set_last_commlib_error(cl_ret);
   }

   if (me_who == QMASTER && getenv("SGE_TEST_SOCKET_BIND") != nullptr) {
      /* this is for testsuite socket bind test (issue 1096 ) */
      struct timeval now{};
      gettimeofday(&now, nullptr);

      /* if this environment variable is set, we wait 60 seconds, or as long as SGE_TEST_SOCKET_BIND_TIME says,
         after communication lib setup */
      int bind_wait = 60;
      if (const char *bind_wait_str = getenv("SGE_TEST_SOCKET_BIND_TIME"); bind_wait_str != nullptr) {
         if (int value = 0; ocs::uti::parse_number(bind_wait_str, value) && value > 0) {
            bind_wait = value;
         }
      }
      DPRINTF("waiting for %d seconds, because environment SGE_TEST_SOCKET_BIND is set\n", bind_wait);
      while (handle != nullptr && now.tv_sec - handle->start_time.tv_sec <= bind_wait) {
         DPRINTF("timeout: " sge_u32 "\n", static_cast<uint32_t>(now.tv_sec - handle->start_time.tv_sec));
         cl_commlib_trigger(handle, 1);
         gettimeofday(&now, nullptr);
      }
      DPRINTF("continue with setup\n");
   }
   DRETURN(cl_ret);
}

/**
 * @brief Set the GDI up for the calling thread, without connecting
 *
 * The commlib setup is done separately or through ocs::gdi::ClientBase::setup_and_enroll(). The user and group
 * of the effective ids must resolve; the names are taken in full, up to MAX_USER_GROUP (CS-3576).
 *
 * @param component_id which program this is
 * @param thread_id which thread of it
 * @param[out] answer_list receives the reason on failure, among them a rejected object model
 * @param is_qmaster_intern_client true for a thread inside qmaster, which
 *        takes the internal path instead of the commlib
 * @return #AE_OK, or #AE_ERROR when the object model is rejected or the environment is incomplete
 */
ocs::gdi::ErrorValue
ocs::gdi::ClientBase::setup(ProgName component_id, ThreadName thread_id, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                            bool is_qmaster_intern_client) {
   DENTER(TOP_LAYER);

   // no client and no thread of a daemon can work without the object model; the caller outputs the reason
   if (std::string reason; !ocs::tom::install_model(ocs::tom::gcs_model(), &reason)) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_CRITICAL, MSG_TOM_MODELREJECTED_S,
                              reason.c_str());
      DRETURN(AE_ERROR);
   }
   component_set_component_id(component_id);
   component_set_qmaster_internal(is_qmaster_intern_client);
   component_set_thread_name(to_cstr(thread_id) ? to_cstr(thread_id) : to_cstr(component_id));

   // TODO: EB: this can be taken from boostrap module instead of accessing the environment again.
   const char *sge_root = getenv("SGE_ROOT");
   if (sge_root == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_CRITICAL, MSG_SGEROOTNOTSET);
      DRETURN(AE_ERROR);
   }

   char user[MAX_USER_GROUP] = "";   // CS-3576: not cut to 127 characters
   if (sge_uid2user(geteuid(), user, sizeof(user), MAX_NIS_RETRIES)) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_CRITICAL, MSG_SYSTEM_RESOLVEUSER);
      DRETURN(AE_ERROR);
   }

   char group[MAX_USER_GROUP] = "";
   if (sge_gid2group(getegid(), group, sizeof(group), MAX_NIS_RETRIES)) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_CRITICAL, MSG_SYSTEM_RESOLVEGROUP);
      DRETURN(AE_ERROR);
   }


   component_set_exit_func(gdi_default_exit_func);

   DRETURN(AE_OK);
}

/**
 * @brief Set the GDI up and register with the commlib in one call
 *
 * @param component_id which program this is
 * @param thread_id which thread of it
 * @param[out] answer_list receives the reason on failure
 * @param display_name name to register under, or nullptr for the default
 * @return #AE_OK on success
 */
ocs::gdi::ErrorValue
ocs::gdi::ClientBase::setup_and_enroll(ProgName component_id, ThreadName thread_id,
                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *display_name) {
   DENTER(TOP_LAYER);

   if (gdi_data_is_setup()) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_WARNING, MSG_GDI_GDI_ALREADY_SETUP);
      DRETURN(AE_ALREADY_SETUP);
   }

   ErrorValue ret = setup(component_id, thread_id, answer_list, false);
   if (ret != AE_OK) {
      DRETURN(ret);
   }

   // setup() forces the component name to the ProgName's string; an optional
   // display_name overrides it (a custom commlib / qping identity) before the
   // commlib handle is created in prepare_enroll().
   if (display_name != nullptr && display_name[0] != '\0') {
      component_set_component_name(display_name);
   }

   if (prepare_enroll(answer_list) != CL_RETVAL_OK) {
      DRETURN(AE_QMASTER_DOWN);
   }

   gdi_data_set_setup(true);

   DRETURN(AE_OK);
}

/**
 * @brief Gdi shutdown
 *
 * This function has to be called before quitting the program. It
 * cancels registration at commd.
 *
 * @note MT-NOTES: ocs::gdi::ClientBase::setup_and_enroll() is MT safe
 */
/**
 * @brief Deregister from the commlib and release the GDI state
 * @return CL_RETVAL_OK on success
 */
int ocs::gdi::ClientBase::shutdown() {
   DENTER(GDI_LAYER);
   gdi_default_exit_func(0);
   DRETURN(0);
}

/**
 * @brief Read the active qmaster host out of the `act_qmaster` file
 *
 * Logs the reason if the file cannot be opened, is empty or contains a name that is too long.
 *
 * @param[out] master_host receives the host name, a buffer of at least CL_MAXHOSTNAMELEN bytes
 * @param master_file path of the `act_qmaster` file
 * @param[out] err_str receives the reason on failure; a std::string since CS-3424, it was a buffer and its size
 * @return 0 on success, -1 on error
 *
 * @note MT-NOTE: get_qm_name() is MT safe
 */
int
ocs::gdi::ClientBase::get_qm_name(char *const master_host, const char *const master_file, std::string &err_str) {
   DENTER(TOP_LAYER);

   if (!master_host || !master_file) {
      if (master_host) {
         err_str = MSG_GDI_NULLPOINTERPASSED;
      }
      DRETURN(-1);
   }

   FILE *fp;
   if (!(fp = fopen(master_file, "r"))) {
      ERROR(MSG_GDI_FOPEN_FAILED, master_file, ocs_strerror(errno));
      err_str = ocs_sprintf(MSG_GDI_OPENMASTERFILEFAILED_S, master_file);
      DRETURN(-1);
   }

   /* read file in one sweep and append O Byte to the end */
   char buf[CL_MAXHOSTNAMELEN * 3 + 1], *cp, *first;
   size_t len;
   if (!(len = fread(buf, 1, CL_MAXHOSTNAMELEN * 3, fp))) {
      err_str = ocs_sprintf(MSG_GDI_READMASTERHOSTNAMEFAILED_S, master_file);
   }
   buf[len] = '\0';

   /* Skip white space including newlines */
   cp = buf;
   while (*cp && (*cp == ' ' || *cp == '\t' || *cp == '\n'))
      cp++;

   first = cp;

   /* read all non-white space characters */
   while (*cp && !(*cp == ' ' || *cp == '\t' || *cp == '\n')) {
      cp++;
   }

   *cp = '\0';
   len = cp - first;

   if (len == 0) {
      ERROR(MSG_GDI_MASTERHOSTNAMEHASZEROLENGTH_S, master_file);
      err_str = ocs_sprintf(MSG_GDI_MASTERHOSTNAMEHASZEROLENGTH_S, master_file);
      FCLOSE(fp);
      DRETURN(-1);
   }

   if (len > CL_MAXHOSTNAMELEN - 1) {
      ERROR(MSG_GDI_MASTERHOSTNAMEEXCEEDSCHARS_SI, master_file, CL_MAXHOSTNAMELEN - 1);
      err_str = ocs_sprintf(MSG_GDI_MASTERHOSTNAMEEXCEEDSCHARS_SI, master_file, CL_MAXHOSTNAMELEN - 1);
      FCLOSE(fp);
      DRETURN(-1);
   }

   FCLOSE(fp);
   // len < CL_MAXHOSTNAMELEN was checked above, the name and its NUL fit into the caller's buffer
   memcpy(master_host, first, len + 1);
   DRETURN(0);
FCLOSE_ERROR:
   DRETURN(-1);
}

/**
 * @brief Read the active qmaster host out of the `act_qmaster` file, without the reason of a failure
 *
 * For callers that only need the logged reason (CS-3424; they passed a nullptr buffer before).
 *
 * @param[out] master_host receives the host name
 * @param master_file path of the `act_qmaster` file
 * @return 0 on success, -1 on error
 *
 * @note MT-NOTE: get_qm_name() is MT safe
 */
int
ocs::gdi::ClientBase::get_qm_name(char *const master_host, const char *const master_file) {
   std::string ignored;
   return get_qm_name(master_host, master_file, ignored);
}

/**
 * @brief Write the active qmaster host into the `act_qmaster` file
 *
 * Writes a temporary file in the same directory and renames it, so that a reader sees either the old or the new
 * content, never an empty file. If the file is a symbolic link, its target is replaced and the link stays.
 *
 * @param master_host the host to record
 * @param master_file path of the `act_qmaster` file
 * @param[out] err_str receives the reason on failure; a std::string since CS-3424, it was an optional buffer
 *            and its size
 * @return 0 on success, -1 on error; the old file is unchanged then
 *
 * @note MT-NOTE: write_qm_name() is MT safe
 */
int
ocs::gdi::ClientBase::write_qm_name(const char *const master_host, const char *const master_file,
                                    std::string &err_str) {
   DENTER(TOP_LAYER);

   // realpath() fails if the file does not exist yet
   const ocs::uti::c_ptr<char> real{realpath(master_file, nullptr)};
   const std::string target = real != nullptr ? real.get() : master_file;
   const std::string tmp = target + ".tmp." + std::to_string(getpid());

   FILE *fp = fopen(tmp.c_str(), "w");
   if (fp == nullptr) {
      err_str = ocs_sprintf(MSG_GDI_OPENWRITEMASTERHOSTNAMEFAILED_SS, tmp.c_str(), ocs_strerror(errno));
      DRETURN(-1);
   }

   // a full file system can show up as late as in fclose()
   bool ok = fprintf(fp, "%s\n", master_host) >= 0;
   ok = fclose(fp) == 0 && ok;
   if (!ok || rename(tmp.c_str(), target.c_str()) != 0) {
      err_str = ocs_sprintf(MSG_GDI_WRITEMASTERHOSTNAMEFAILED_S, master_file);
      unlink(tmp.c_str());
      DRETURN(-1);
   }
   DRETURN(0);
}

/**
 * @brief Write the active qmaster host into the `act_qmaster` file, without the reason of a failure
 *
 * For callers that do not report the reason (CS-3424; they passed a nullptr buffer before).
 *
 * @param master_host the host to record
 * @param master_file path of the `act_qmaster` file
 * @return 0 on success, -1 on error; the old file is unchanged then
 *
 * @note MT-NOTE: write_qm_name() is MT safe
 */
int
ocs::gdi::ClientBase::write_qm_name(const char *const master_host, const char *const master_file) {
   std::string ignored;
   return write_qm_name(master_host, master_file, ignored);
}

/**
 * @brief The host qmaster currently runs on
 *
 * @param reread true to re-read `act_qmaster` rather than use the cached
 *        value — needed after a failover
 * @return the host name; owned by the GDI, do not free
 */
const char *
ocs::gdi::ClientBase::gdi_get_act_master_host(bool reread) {
   DENTER(BASIS_LAYER);

   if (const char *old_master_host = gdi_data_get_master_host(); old_master_host == nullptr || reread) {
      char master_name[CL_MAXHOSTNAMELEN];
      uint64_t now = sge_get_gmt64();

      /* fix system clock moved back situation */
      if (gdi_data_get_timestamp_qmaster_file() > now) {
         gdi_data_set_timestamp_qmaster_file(0);
      }

      if (old_master_host == nullptr || now - gdi_data_get_timestamp_qmaster_file() >= sge_gmt32_to_gmt64(30)) {
         /* re-read act qmaster file (max. every 30 seconds) */
         DPRINTF("re-read actual qmaster file\n");
         gdi_data_set_timestamp_qmaster_file(now);

         // get_qm_name() logs the reason itself
         if (ocs::gdi::ClientBase::get_qm_name(master_name, bootstrap_get_act_qmaster_file()) == -1) {
            DRETURN(nullptr);
         }
         DPRINTF("(re-)read act_qmaster file. Old master host: " SFQ ". New master host " SFQ "\n",
            old_master_host != nullptr ? old_master_host : "<nullptr>", master_name);
         /*
         ** TODO: thread locking needed here ?
         */
         // only overwrite the master host name in gdi if it actually changed
         // gdi_set_master_host() frees the old name, old_master_host must not be used afterwards
         [[maybe_unused]] bool master_host_changed =
            old_master_host != nullptr && strcmp(old_master_host, master_name) != 0;
         if (old_master_host == nullptr || master_host_changed) {
            gdi_set_master_host(master_name);
            old_master_host = nullptr;
         }

         // Update the client certificate if the qmaster host name changed.
         // Old_master_host is nullptr in the first call, here nothing is to be done.
         if (Bootstrap::has_security_mode(Bootstrap::BS_SEC_MODE_TLS)) {
   #if defined(OCS_WITH_OPENSSL)
            // Need a new context
            //       - when the master host changed
            //       - when the client certificate was renewed
            // Only update the SSL context if we already had one == when commlib was already initialized.
            cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
            if (handle != nullptr) {
               bool certificate_updated = cl_commlib_handle_ssl_client_context_refreshed(handle);
               // Also retry while the client certificate is still pending —
               // i.e. prepare_enroll() deferred client TLS setup because the
               // cert file derived from act_qmaster did not yet exist on disk
               // (see CS-2258 and gdi_setup_tls_config()).
               bool client_cert_pending = gdi_data_get_tls_client_cert_pending();
               if (master_host_changed || certificate_updated || client_cert_pending) {
                  ocs::tom::ListPtr<ocs::tom::AN> answer_list;
                  int cl_ret = gdi_update_client_tls_config(&answer_list, master_name);
                  if (cl_ret != CL_RETVAL_OK) {
                     answer_list_output(&answer_list);
                     // While we are still waiting for the qmaster cert to
                     // appear, do not fail the lookup just because the update
                     // could not complete — the caller (e.g. gdi_wait_for_conf)
                     // will retry on the next re-read of act_qmaster. Only
                     // treat this as a hard failure when an already-working
                     // TLS configuration breaks.
                     if (!client_cert_pending) {
                        DRETURN(nullptr);
                     }
                  } else {
                     answer_list.reset();
                  }
               }
            }
   #else
               DPRINTF(SFNMAX, MSG_SSL_NOT_BUILT_IN);
   #endif
         }
      }
   }
   DRETURN(gdi_data_get_master_host());
}

/**
 * @brief Is qmaster reachable?
 *
 * A qmaster that is still reading its spooled data refuses the connection of most components for now (CS-3522).
 * It is running then, but does not answer requests yet; this is reported as #CL_RETVAL_SERVICE_NOT_READY, so a
 * caller can wait a little and try again instead of taking qmaster as down. It is reported only when the
 * connection this status request was queued on was refused, not for a refusal another thread of the process got.
 *
 * @param[out] answer_list not used, the reason is not reported
 * @param[out] not_ready_reason receives the reason qmaster gave when it refused the connection for now, may be
 *             nullptr
 * @param[out] application_status receives the application status qmaster answered with, untouched without an
 *             answer; may be nullptr
 * @param[out] info receives the status info qmaster answered with, untouched without one; may be nullptr
 * @return CL_RETVAL_OK when qmaster answered, #CL_RETVAL_SERVICE_NOT_READY when it refused the connection for now,
 *         another `CL_RETVAL_*` code when it could not be reached
 */
int
ocs::gdi::ClientBase::gdi_is_alive(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, std::string *not_ready_reason,
                                   unsigned long *application_status, std::string *info) {
   DENTER(TOP_LAYER);

   cl_com_handle_t *handle = cl_com_get_handle(component_get_component_name(), 0);
   if (handle == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   /*
    * update endpoint information of qmaster in commlib
    * qmaster could have changed due to migration
    */
   constexpr int comp_id = 1;
   const char *comp_name = to_cstr(QMASTER);
   const uint32_t comp_port = bootstrap_get_sge_qmaster_port();
   const char *comp_host = gdi_get_act_master_host(false);
   cl_com_append_known_endpoint_from_name((char *) comp_host, (char *) comp_name, comp_id,
                                          (int)comp_port, CL_CM_AC_DISABLED, true);

   DPRINTF("to->comp_host, to->comp_name, to->comp_id: %s/%s/%d\n", comp_host ? comp_host : "", comp_name ? comp_name : "", comp_id);
   std::unique_ptr<ocs::comm::StatusInfo> status;
   uint64_t connection_serial = 0;
   int cl_ret = cl_commlib_get_endpoint_status(handle, (char *) comp_host, (char *) comp_name, comp_id, status,
                                               &connection_serial);
   if (cl_ret == CL_RETVAL_OK) {
      DEBUG(SFNMAX, MSG_GDI_QMASTER_STILL_RUNNING);
   } else if (cl_com_connection_refused_not_ready(handle, connection_serial, not_ready_reason)) {
      // qmaster is running, but still starting up (CS-3522)
      DPRINTF("qmaster refused the connection for now, it is still starting up\n");
      cl_ret = CL_RETVAL_SERVICE_NOT_READY;
   }

   if (status != nullptr) {
      DEBUG(MSG_GDI_ENDPOINT_UPTIME_UU, static_cast<uint32_t>(status->runtime), static_cast<uint32_t>(status->application_status));
      if (application_status != nullptr) {
         *application_status = status->application_status;
      }
      if (info != nullptr && status->info) {
         *info = *status->info;
      }
      status.reset();
   }

   DRETURN(cl_ret);
}
