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

/** @file
 * @brief The commlib's public interface
 */

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/time.h>
#include <sys/resource.h>
#include <cerrno>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_hostname.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_signal.h"
#include "uti/sge_log.h"
#include "uti/sge_time.h"
#include "uti/sge_stdlib.h"

#include "comm/cl_commlib.h"
#include "comm/cl_handle_list.h"
#include "comm/cl_connection_list.h"
#include "comm/cl_app_message_queue.h"
#include "comm/cl_message_list.h"
#include "comm/cl_host_list.h"
#include "comm/cl_endpoint_list.h"
#include "comm/cl_application_error_list.h"
#include "comm/cl_host_alias_list.h"
#include "comm/cl_fd_list.h"
#include "comm/cl_communication.h"
#include "comm/cl_tcp_framework.h"
#include "comm/lists/cl_parameter_list.h"
#include "comm/lists/cl_raw_list_lock.h"
#include "comm/lists/cl_util.h"

#include "comm/msg_commlib.h"

/* enable more commlib logging by definening CL_DO_COMMLIB_DEBUG at compile time */

/** @def CL_DO_SEND_ACK_AT_COMMLIB_LAYER
 * @brief Acknowledge a message on arrival rather than on delivery
 *
 * Defined: the commlib acknowledges as soon as it has the message. Not
 * defined: it waits until the application takes the message out.
 *
 * The difference is what an acknowledgement means to the sender - "it
 * arrived" or "it was picked up". Only `CL_MIH_MAT_SYNC` promises the latter
 * regardless.
 */
#if 1
#define CL_DO_SEND_ACK_AT_COMMLIB_LAYER
#endif

static void cl_thread_read_write_thread_cleanup_function(cl_thread_settings_t *thread_config);

static int cl_commlib_delete_handle_threads(cl_com_handle_t *handle);

static void cl_com_default_application_debug_client_callback(int dc_connected, int debug_level);

static int cl_commlib_check_callback_functions();

static int cl_commlib_check_connection_count(cl_com_handle_t *handle);

static int cl_commlib_calculate_statistic(cl_com_handle_t *handle, bool force_update, bool lock_list);

static int cl_commlib_handle_debug_clients(cl_com_handle_t *handle, bool lock_list);

static int cl_commlib_handle_connection_read(cl_com_connection_t *connection);

static int cl_commlib_handle_connection_write(cl_com_connection_t *connection);

static int cl_commlib_finish_request_completeness(cl_com_connection_t *connection);

static int cl_commlib_handle_connection_ack_timeouts(cl_com_connection_t *connection);

static int cl_commlib_send_ack_message(cl_com_connection_t *connection, cl_com_message_t *message);

static int cl_commlib_send_ccm_message(cl_com_connection_t *connection);

static int cl_commlib_send_ccrm_message(cl_com_connection_t *connection);

static int cl_commlib_send_sim_message(cl_com_connection_t *connection, unsigned long *mid);

static int cl_commlib_send_sirm_message(cl_com_connection_t *connection,
                                        cl_com_message_t *message,     /* message id of SIM */
                                        unsigned long starttime,
                                        unsigned long runtime,
                                        unsigned long buffered_read_messages,
                                        unsigned long buffered_write_messages,
                                        unsigned long connection_count,
                                        unsigned long application_status,
                                        const char *infotext);

static int cl_com_trigger(cl_com_handle_t *handle, int synchron);

/* threads functions */
static void *cl_com_trigger_thread(void *t_conf);

static void *cl_com_handle_service_thread(void *t_conf);

static void *cl_com_handle_write_thread(void *t_conf);

static void *cl_com_handle_read_thread(void *t_conf);

static int cl_com_handle_ccm_process(cl_com_connection_t *connection);

static int cl_commlib_append_message_to_connection(cl_com_handle_t *handle,
                                                   cl_com_endpoint_t *endpoint,
                                                   cl_xml_ack_type_t ack_type,
                                                   ocs::ByteBuffer &&payload,
                                                   unsigned long response_mid,
                                                   unsigned long tag,
                                                   unsigned long *mid);

/* global lists */

/* cl_com_handle_list
 * ==================
 *
 * Each entry in this list is a service handler connection */
static pthread_mutex_t cl_com_handle_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_handle_list = nullptr;


/* cl_com_log_list
 * ===============
 *
 * Each entry in this list can be logged via cl_log_list_flush()
 *
 * also used for setting cl_commlib_debug_resolvable_hosts and cl_commlib_debug_unresolvable_hosts
 */
static pthread_mutex_t cl_com_log_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_log_list = nullptr;
static char *cl_commlib_debug_resolvable_hosts = nullptr;
static char *cl_commlib_debug_unresolvable_hosts = nullptr;

/* SGE_ADDRESS_FROM_HOSTNAME overrides what the bootstrap file asked for. It exists so
   the conversion can be exercised by a client that never reads a bootstrap file. */
static char *cl_commlib_env_address_from_hostname = nullptr;

/* cl_com_host_list
 * ================
 *
 * Each entry in this list is a cached cl_get_hostbyname()
   or cl_gethostbyaddr() call */
static pthread_mutex_t cl_com_host_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_host_list = nullptr;

/* cl_com_endpoint_list
 * ====================
 *
 * Each entry in this list is a known endpoint */
static pthread_mutex_t cl_com_endpoint_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_endpoint_list = nullptr;

/* cl_com_thread_list
 * ================
 *
 * Each entry is a thread from cl_thread.c module
 */
static pthread_mutex_t cl_com_thread_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_thread_list = nullptr;

/* cl_com_application_error_list
 * =============================
 *
 * Each entry is an error which has to provided to the application
 *
 */
static pthread_mutex_t cl_com_application_error_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_application_error_list = nullptr;

/* cl_com_parameter_list
 * =========================
 *
 * Each entry in this list is a parameter out
   the qmaster params */
static pthread_mutex_t cl_com_parameter_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *cl_com_parameter_list = nullptr;

static void cl_commlib_app_message_queue_cleanup(cl_com_handle_t *handle);


/* global flags/variables */

/* cl_com_create_threads
 * =====================
 *
 * If set to 0, no threads are used */
static cl_thread_mode_t cl_com_create_threads = CL_NO_THREAD;


/* global application function pointer for statistic calculation */
/* see cl_commlib_calculate_statistic() */
static pthread_mutex_t cl_com_application_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_app_status_func_t cl_com_application_status_func = nullptr;

/* global application function pointer for errors */
/* JG: TODO: we don't need this mutex, just lock cl_com_application_error_list instead. */
static pthread_mutex_t cl_com_error_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_error_func_t cl_com_error_status_func = nullptr;

/* global application function pointer for getting tag id names */
static pthread_mutex_t cl_com_tag_name_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_tag_name_func_t cl_com_tag_name_func = nullptr;

/* global application function pointer for debug clients */
static pthread_mutex_t cl_com_debug_client_callback_func_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_app_debug_client_func_t cl_com_debug_client_callback_func = cl_com_default_application_debug_client_callback;

static pthread_mutex_t cl_com_ssl_setup_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_ssl_setup_t *cl_com_ssl_setup_config = nullptr;

/* external fd-list mutex */
static pthread_mutex_t cl_com_external_fd_list_setup_mutex = PTHREAD_MUTEX_INITIALIZER;

/* this is the offical commlib boolean parameter setup
   TODO: merge all global settings into this structure */
/** @brief The commlib's process wide settings
 *
 * @todo All global settings should be merged into this structure; most still
 *       live in file scope variables beside it.
 */
typedef struct cl_com_global_settings_def {
   bool delayed_listen;   ///< Do not accept connections until the application says it is ready
   bool trust_client_hostname; ///< Accept the host name a client announces, without checking it against its address

   /** Format the address of a client is derived from, instead of resolving its host
       name; nullptr while names are resolved as usual */
   char *address_from_hostname;
} cl_com_global_settings_t;

/** @brief What the read and write threads are handed at startup */
typedef struct cl_com_thread_data_def {
   cl_com_handle_t *handle;      ///< The handle the thread works for
   cl_com_poll_t *poll_handle;   ///< The `poll()` arrays, when polling is enabled
} cl_com_thread_data_t;

static pthread_mutex_t cl_com_global_settings_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_com_global_settings_t cl_com_global_settings = {false, false, nullptr};

static int cl_message_list_append_send(cl_com_connection_t *c, cl_com_message_t *m, int l);

static int cl_message_list_remove_send(cl_com_connection_t *c, cl_com_message_t *m, int l);

static int cl_message_list_append_receive(cl_com_connection_t *c, cl_com_message_t *m, int l);

static int cl_message_list_remove_receive(cl_com_connection_t *c, cl_com_message_t *m, int l);

/*
 * Prevent these functions made inline by compiler. This is
 * necessary for Solaris 10 dtrace pid provider to work.
 */
#ifdef SOLARIS
#pragma no_inline(cl_message_list_append_send, cl_message_list_remove_send, cl_message_list_append_receive, cl_message_list_remove_receive)
#endif

static int cl_message_list_append_send(cl_com_connection_t *c, cl_com_message_t *m, int l) {
   return cl_message_list_append_message(c->send_message_list, m, l);
}

static int cl_message_list_remove_send(cl_com_connection_t *c, cl_com_message_t *m, int l) {
   return cl_message_list_remove_message(c->send_message_list, m, l);
}

static int cl_message_list_append_receive(cl_com_connection_t *c, cl_com_message_t *m, int l) {
   return cl_message_list_append_message(c->received_message_list, m, l);
}

static int cl_message_list_remove_receive(cl_com_connection_t *c, cl_com_message_t *m, int l) {
   return cl_message_list_remove_message(c->received_message_list, m, l);
}

/** @brief The host name cache
 * @return the list of #cl_com_host_spec_t, or nullptr before setup
 */
cl_raw_list_t *cl_com_get_host_list() {
   cl_raw_list_t *host_list = nullptr;
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   host_list = cl_com_host_list;
   return host_list;
}

/** @brief The endpoints the commlib knows about
 * @return the list, or nullptr before setup
 */
cl_raw_list_t *cl_com_get_endpoint_list() {
   cl_raw_list_t *endpoint_list = nullptr;
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   endpoint_list = cl_com_endpoint_list;
   return endpoint_list;
}

/** @brief The commlib's log message queue
 * @return the list, or nullptr before setup
 */
cl_raw_list_t *cl_com_get_log_list() {
   cl_raw_list_t *log_list = nullptr;
   ocs::uti::ScopedMutex log_list_mutex_lock("cl_com_log_list_mutex", &cl_com_log_list_mutex);
   log_list = cl_com_log_list;
   return log_list;
}

/** @brief Register the hook answering a SIM, i.e. `qping -info`
 * @param status_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_status_func(cl_app_status_func_t status_func) {
   ocs::uti::ScopedMutex application_mutex_lock("cl_com_application_mutex", &cl_com_application_mutex);
   cl_com_application_status_func = *status_func;
   return CL_RETVAL_OK;
}

/** @brief Read one commlib parameter
 * @param parameter the name
 * @param value receives the value; the caller frees it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_parameter_list_value(const char *parameter, char **value) {
   cl_parameter_list_elem_t *elem = nullptr;
   int retval = CL_RETVAL_UNKNOWN_PARAMETER;

   if (parameter == nullptr || value == nullptr || *value != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   cl::RawListLock parameter_list_lock(cl_com_parameter_list);
   if (!parameter_list_lock.ok()) {
      return parameter_list_lock.error();
   }
   elem = cl_parameter_list_get_first_elem(cl_com_parameter_list);
   while (elem != nullptr) {
      if (strcmp(elem->parameter, parameter) == 0) {
         /* found matching element */
         *value = strdup(elem->value);
         if (*value == nullptr) {
            retval = CL_RETVAL_MALLOC;
         } else {
            retval = CL_RETVAL_OK;
         }
         break;
      }
      elem = cl_parameter_list_get_next_elem(elem);
   }
   return retval;
}

/** @brief All parameters as one `name=value,...` string
 * @param param_string receives the string; the caller frees it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_parameter_list_string(char **param_string) {
   int retval = CL_RETVAL_UNKNOWN_PARAMETER;

   if (*param_string != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   retval = cl_parameter_list_get_param_string(cl_com_parameter_list, param_string, 1);
   return retval;
}

/** @brief Set one commlib parameter
 * @param parameter the name
 * @param value the value
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_parameter_list_value(const char *parameter, const char *value) {
   cl_parameter_list_elem_t *elem = nullptr;
   int retval = CL_RETVAL_UNKNOWN_PARAMETER;

   if (parameter == nullptr || value == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);

   cl::RawListLock parameter_list_lock(cl_com_parameter_list);
   if (!parameter_list_lock.ok()) {
      return parameter_list_lock.error();
   }
   elem = cl_parameter_list_get_first_elem(cl_com_parameter_list);
   while (elem != nullptr) {
      if (strcmp(elem->parameter, parameter) == 0) {
         /* found matching element */
         if (elem->value != nullptr) {
            sge_free(&(elem->value));
         }
         elem->value = strdup(value);
         if (elem->value == nullptr) {
            retval = CL_RETVAL_MALLOC;
         } else {
            retval = CL_RETVAL_OK;
         }
      }
      elem = cl_parameter_list_get_next_elem(elem);
   }
   if (retval == CL_RETVAL_UNKNOWN_PARAMETER) {
      retval = cl_parameter_list_append_parameter(cl_com_parameter_list, parameter, value, 0);
   }
   return retval;
}

/** @brief Forget one commlib parameter
 * @param parameter the name
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_parameter_list_value(const char *parameter) {
   int retval = CL_RETVAL_OK;
   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   retval = cl_parameter_list_remove_parameter(cl_com_parameter_list, parameter, 1);
   return retval;
}

/** @brief Apply a whole `name=value,...` parameter string at once
 * @param parameter the string
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_update_parameter_list(char *parameter) {
   int retval = CL_RETVAL_OK;
   const char *param_token = nullptr;
   struct saved_vars_s *context = nullptr;

   cl_com_set_parameter_list_value("gdi_timeout", "60");
   cl_com_set_parameter_list_value("gdi_retries", "0");
   cl_com_set_parameter_list_value("cl_ping", "false");

   /*begin to parse*/
   param_token = sge_strtok_r(parameter, ",; ", &context);

   /*overriding the default values with values found in qmaster_params*/
   while (param_token != nullptr) {
      if (strstr(param_token, "gdi_timeout") || strstr(param_token, "gdi_retries") || strstr(param_token, "cl_ping")) {
         char *sub_token1 = nullptr;
         char *sub_token2 = nullptr;
         struct saved_vars_s *context2 = nullptr;
         sub_token1 = sge_strtok_r(param_token, "=", &context2);
         sub_token2 = sge_strtok_r(nullptr, "=", &context2);

         if (sub_token2 != nullptr) {
            if (strstr(sub_token1, "gdi_timeout") || strstr(sub_token1, "gdi_retries")) {
               if (sge_str_is_number(sub_token2)) {
                  cl_com_set_parameter_list_value((const char *) sub_token1, sub_token2);
               }
            } else {
               if (strstr(sub_token1, "cl_ping")) {
                  if ((strncasecmp(sub_token2, "true", sizeof("true") - 1) == 0 &&
                       strlen(sub_token2) == sizeof("true") - 1) ||
                      ((strncasecmp(sub_token2, "false", sizeof("false") - 1) == 0) &&
                       strlen(sub_token2) == sizeof("false") - 1)) {
                     cl_com_set_parameter_list_value((const char *) sub_token1, sub_token2);
                  }
               }
            }
         }
         sge_free_saved_vars(context2);
      }
      param_token = sge_strtok_r(nullptr, ",; ", &context);
   }
   sge_free_saved_vars(context);
   return retval;
}


/* The only errors supported by error func calls are:
    CL_RETVAL_UNKNOWN:             when CRM contains unexpected error
    CL_RETVAL_ACCESS_DENIED:       when CRM says that access to service is denied
    CL_CRM_CS_ENDPOINT_NOT_UNIQUE: when CRM says that there is already an endpoint with this id connected */
/** @brief Register the hook taking queued commlib errors
 * @param error_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_error_func(cl_error_func_t error_func) {
   ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   cl_com_error_status_func = *error_func;
   return CL_RETVAL_OK;
}

/** @brief Register the hook naming message tags for debug clients
 * @param tag_name_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_tag_name_func(cl_tag_name_func_t tag_name_func) {
   ocs::uti::ScopedMutex tag_name_mutex_lock("cl_com_tag_name_mutex", &cl_com_tag_name_mutex);
   cl_com_tag_name_func = *tag_name_func;
   return CL_RETVAL_OK;
}

/** @brief Copy the registered hooks onto a new connection
 * @param connection the connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_callback_functions(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* set global error function from application */
   ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   connection->error_func = cl_com_error_status_func;
   error_mutex_lock.unlock();

   /* set global tag name function from application */
   ocs::uti::ScopedMutex tag_name_mutex_lock("cl_com_tag_name_mutex", &cl_com_tag_name_mutex);
   connection->tag_name_func = cl_com_tag_name_func;
   tag_name_mutex_lock.unlock();

   return CL_RETVAL_OK;
}

/** @brief Queue an error for the application to pick up
 *
 * The commlib cannot write to the application's log, so it queues errors and
 * the application drains them - see #cl_application_error_list_elem_t.
 *
 * @param cl_err_type the level
 * @param cl_error the `CL_RETVAL_*` code
 * @param cl_info_text additional text, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_push_application_error(cl_log_t cl_err_type, int cl_error, const char *cl_info_text) {
   const char *cl_info = cl_info_text;
   int retval = CL_RETVAL_OK;

   if (cl_info == nullptr) {
      cl_info = MSG_CL_COMMLIB_NO_ADDITIONAL_INFO;
      retval = CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   if (cl_com_error_status_func != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "add application error id: ", cl_get_error_text(cl_error));
      CL_LOG_STR(CL_LOG_INFO, "add application error: ", cl_info);
      cl_application_error_list_push_error(cl_com_application_error_list, cl_err_type, cl_error, cl_info, 1);
   } else {
      retval = CL_RETVAL_UNKNOWN;
      CL_LOG(CL_LOG_ERROR, "no application error function set");
      CL_LOG_STR(CL_LOG_ERROR, "ignore application error id: ", cl_get_error_text(cl_error));
      CL_LOG_STR(CL_LOG_ERROR, "ignore application error: ", cl_info);
   }
   return retval;
}

/**
 * @brief Hand the queued application errors to the application's error function
 *
 * Only called in the application's context (not by a commlib thread). cl_com_error_mutex and the application
 * error list are held by scoped guards while the list is drained.
 *
 * @return CL_RETVAL_OK, or the lock error if the application error list cannot be locked; nothing is handed over
 *         then
 */
static int cl_commlib_check_callback_functions() {
   /*
    * This function will call application callback functions in context
    * of application. This happens when application is calling
    * cl_commlib_send_message(), cl_commlib_receive_message() and
    * cl_com_cleanup_commlib(), because
    * this is the only chance to be in the application context (thread).
    *
    */
   cl_thread_settings_t *actual_thread = nullptr;
   bool is_commlib_thread = false;

   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         break;
      default:
         actual_thread = cl_thread_get_thread_config();
         if (actual_thread != nullptr) {
            if (actual_thread->thread_type == CL_TT_COMMLIB) {
               CL_LOG(CL_LOG_INFO, "called by commlib internal thread");
               is_commlib_thread = true;
            }
         }
         break;
   }

   /* check if caller is application (thread) */
   if (!is_commlib_thread) {
      cl_application_error_list_elem_t *elem = nullptr;

      CL_LOG(CL_LOG_INFO, "called by commlib external thread");

      /* here we are in application context, we can call trigger functions */
      ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
      cl::RawListLock error_list_lock(cl_com_application_error_list);
      if (!error_list_lock.ok()) {
         // nothing to hand over before cl_com_setup_commlib(); a mutex error is logged by the lock
         return error_list_lock.error();
      }
      while ((elem = cl_application_error_list_get_first_elem(cl_com_application_error_list)) != nullptr) {
         cl_raw_list_remove_elem(cl_com_application_error_list, elem->raw_elem);

         /* now trigger application error func */
         if (cl_com_error_status_func != nullptr) {
            CL_LOG(CL_LOG_INFO, "triggering application error function");
            cl_com_error_status_func(elem);
         } else {
            CL_LOG(CL_LOG_WARNING, "can't trigger application error function: no function set");
         }

         sge_free(&(elem->cl_info));
         sge_free(&elem);
         elem = nullptr;
      }
   }
   return CL_RETVAL_OK;
}


/**
 * @brief Check whether commlib setup was called
 *
 * This function returns true when cl_com_setup_commlib() was called
 * at least one time.
 *
 * @return true:  cl_com_setup_commlib() was done false: There was no commlib setup till now
 *
 * @note MT-NOTE: cl_com_setup_commlib_complete() is MT safe
 *
 * @see #cl_com_setup_commlib
 */
/** @brief Has #cl_com_setup_commlib finished?
 * @return true when the commlib is ready for handles
 */
bool cl_com_setup_commlib_complete() {
   bool setup_complete = false;

   ocs::uti::ScopedMutex log_list_mutex_lock("cl_com_log_list_mutex", &cl_com_log_list_mutex);
   if (cl_com_log_list != nullptr) {
      setup_complete = true;
   }
   return setup_complete;
}

/* the cl_com_get_(un)resolvable_hosts functions don't need a mutex,
 * because the memory is malloced in cl_com_setup_commlib()
 * and freed in cl_com_cleanup_commlib()
 */
/** @brief The hosts the cache resolved successfully
 * @return a printable list; the caller frees it
 */
char *cl_com_get_resolvable_hosts() {
   return cl_commlib_debug_resolvable_hosts;
}

/** @brief The hosts the cache failed to resolve
 *
 * Failures are cached too, so that a host which does not resolve is not
 * looked up again on every attempt - this is how to see them.
 *
 * @return a printable list; the caller frees it
 */
char *cl_com_get_unresolvable_hosts() {
   return cl_commlib_debug_unresolvable_hosts;
}

/** @brief Is this descriptor usable?
 * @param fd the descriptor
 * @return true when it is open and below the process limit
 */
bool cl_com_is_valid_fd(int fd) {

   if (fd < 0) {
      CL_LOG_INT(CL_LOG_WARNING, "filedescriptor is < 0: ", fd);
      return false;
   }

   return true;
}

/** @brief Start the commlib, once per process
 *
 * @param t_mode      whether the commlib runs threads of its own
 * @param debug_level how much to log
 * @param flush_func  the application's log writer, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_commlib(cl_thread_mode_t t_mode, cl_log_t debug_level, cl_log_func_t flush_func) {
   int ret_val = CL_RETVAL_OK;
   cl_thread_settings_t *thread_p = nullptr;
   bool duplicate_call = false;
   bool different_thread_mode = false;
   char *help = nullptr;

   /* setup global log list */
   ocs::uti::ScopedMutex log_list_mutex_lock("cl_com_log_list_mutex", &cl_com_log_list_mutex);
   help = getenv("SGE_COMMLIB_DEBUG_RESOLVE");
   if (help != nullptr) {
      if (cl_commlib_debug_resolvable_hosts == nullptr) {
         cl_commlib_debug_resolvable_hosts = strdup(help);
      }
   }
   help = getenv("SGE_COMMLIB_DEBUG_NO_RESOLVE");
   if (help != nullptr) {
      if (cl_commlib_debug_unresolvable_hosts == nullptr) {
         cl_commlib_debug_unresolvable_hosts = strdup(help);
      }
   }
   help = getenv("SGE_ADDRESS_FROM_HOSTNAME");
   if (help != nullptr) {
      /* the format is handed to snprintf() to build a host name, so it is checked
         here as well and not only where the bootstrap file is read */
      if (!sge_hostname_format_valid(help)) {
         CL_LOG_STR(CL_LOG_ERROR, "SGE_ADDRESS_FROM_HOSTNAME is not a usable format:", help);
      } else if (cl_commlib_env_address_from_hostname == nullptr) {
         cl_commlib_env_address_from_hostname = strdup(help);
      }
   }

   if (cl_com_log_list != nullptr) {
      duplicate_call = true;
      if (cl_com_handle_list != nullptr) {
         if (cl_raw_list_get_elem_count(cl_com_handle_list) > 0) {
            if (cl_com_create_threads != t_mode) {
               different_thread_mode = true;
            }
         }
      }
   }

   if (cl_com_log_list == nullptr) {
#ifdef CL_DO_COMMLIB_DEBUG
      ret_val = cl_log_list_setup(&cl_com_log_list, "main", 0, /* CL_LOG_FLUSHED */ CL_LOG_IMMEDIATE  , nullptr );
#else
      ret_val = cl_log_list_setup(&cl_com_log_list, "main", 0, /* CL_LOG_FLUSHED */ CL_LOG_IMMEDIATE, flush_func);
#endif
      if (cl_com_log_list == nullptr) {
         log_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   log_list_mutex_lock.unlock();
   cl_log_list_set_log_level(cl_com_log_list, debug_level);

   if (duplicate_call) {
      CL_LOG(CL_LOG_WARNING, "duplicate call to cl_com_setup_commlib()");
   }

   if (different_thread_mode) {
      CL_LOG(CL_LOG_ERROR, "duplicate call to cl_com_setup_commlib() with different thread mode");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_COMMLIB_SETUP_ALREADY_CALLED,
                                        MSG_CL_COMMLIB_CANT_SWITCH_THREAD_MODE_WITH_EXISTING_HANDLES);
   } else {
      cl_com_create_threads = t_mode;
   }

   /* setup global application error list */
   ocs::uti::ScopedMutex error_list_mutex_lock("cl_com_application_error_list_mutex",
                                               &cl_com_application_error_list_mutex);
   if (cl_com_application_error_list == nullptr) {
      ret_val = cl_application_error_list_setup(&cl_com_application_error_list, "application errors");
      if (cl_com_application_error_list == nullptr) {
         error_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   error_list_mutex_lock.unlock();

   /* setup global cl_com_handle_list */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);
   if (cl_com_handle_list == nullptr) {
      ret_val = cl_handle_list_setup(&cl_com_handle_list, "handle list");
      if (cl_com_handle_list == nullptr) {
         handle_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   handle_list_mutex_lock.unlock();

   /* setup global host list */
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   if (cl_com_host_list == nullptr) {
      ret_val = cl_host_list_setup(&cl_com_host_list, "global_host_cache", CL_SHORT, nullptr, nullptr, 0, 0, 0, true);
      if (cl_com_host_list == nullptr) {
         host_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   host_list_mutex_lock.unlock();

   /* setup global endpoint list */
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   if (cl_com_endpoint_list == nullptr) {
      ret_val = cl_endpoint_list_setup(&cl_com_endpoint_list, "global_endpoint_list", 0, 0, true);
      if (cl_com_endpoint_list == nullptr) {
         endpoint_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   endpoint_list_mutex_lock.unlock();

   /* setup global parameter list */
   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      ret_val = cl_parameter_list_setup(&cl_com_parameter_list, "global_parameter_list");
      if (cl_com_parameter_list == nullptr) {
         parameter_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         return ret_val;
      }
   }
   parameter_list_mutex_lock.unlock();

   /* setup global thread list */
   ocs::uti::ScopedMutex thread_list_mutex_lock("cl_com_thread_list_mutex", &cl_com_thread_list_mutex);
   switch (cl_com_create_threads) {
      case CL_NO_THREAD: {
         CL_LOG(CL_LOG_INFO, "no threads enabled");
         break;
      }
      case CL_RW_THREAD: {
         if (cl_com_thread_list == nullptr) {
            ret_val = cl_thread_list_setup(&cl_com_thread_list, "global_thread_list");
            if (cl_com_thread_list == nullptr) {
               thread_list_mutex_lock.unlock();
               CL_LOG(CL_LOG_ERROR, "could not setup thread list");
               cl_com_cleanup_commlib();
               return ret_val;
            }
            CL_LOG(CL_LOG_INFO, "starting trigger thread ...");

            {
               sigset_t old_sigmask;
               sge_thread_block_all_signals(&old_sigmask);

               ret_val = cl_thread_list_create_thread(cl_com_thread_list,
                                                      &thread_p,
                                                      cl_com_log_list,
                                                      "trigger_thread", 1, cl_com_trigger_thread, nullptr, nullptr,
                                                      CL_TT_COMMLIB);
               pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
            }

            if (ret_val != CL_RETVAL_OK) {
               thread_list_mutex_lock.unlock();
               CL_LOG(CL_LOG_ERROR, "could not start trigger_thread");
               cl_com_cleanup_commlib();
               return ret_val;
            }
         }
         break;
      }
   }
   thread_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cl_comm_setup_commlib() done");
   cl_commlib_check_callback_functions();

   if (different_thread_mode) {
      return CL_RETVAL_COMMLIB_SETUP_ALREADY_CALLED;
   }

   return CL_RETVAL_OK;
}

/** @brief Shut the commlib down, once per process
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cleanup_commlib() {
   int ret_val = CL_RETVAL_OK;
   cl_thread_settings_t *thread_p = nullptr;
   cl_handle_list_elem_t *elem = nullptr;

   /* lock handle list mutex */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);

   if (cl_com_handle_list == nullptr) {
      handle_list_mutex_lock.unlock();
      /* cleanup already called or cl_com_setup_commlib() was not called */
      return CL_RETVAL_PARAMS;
   }

   CL_LOG(CL_LOG_INFO, "cleanup commlib ...");

   cl_commlib_check_callback_functions(); /* flush all callbacks to application */

   /* shutdown all connection handle objects (and threads) */
   while ((elem = cl_handle_list_get_first_elem(cl_com_handle_list)) != nullptr) {
      const cl_com_handle_t *handle = elem->handle;
      const int shutdown_result = cl_commlib_shutdown_handle(elem->handle, false);
      // a handle that could not be shut down stays first in the list: stop instead of trying it forever
      if (shutdown_result != CL_RETVAL_OK && (elem = cl_handle_list_get_first_elem(cl_com_handle_list)) != nullptr &&
          elem->handle == handle) {
         CL_LOG_STR(CL_LOG_ERROR, "cannot shut down handle, stopping commlib cleanup of the handles:",
                    cl_get_error_text(shutdown_result));
         break;
      }
   }

   CL_LOG(CL_LOG_INFO, "cleanup thread list ...");
   /* cleanup global thread list */
   ocs::uti::ScopedMutex thread_list_mutex_lock("cl_com_thread_list_mutex", &cl_com_thread_list_mutex);
   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         CL_LOG(CL_LOG_INFO, "no threads enabled");
         break;
      case CL_RW_THREAD:
         CL_LOG(CL_LOG_INFO, "shutdown trigger thread ...");
         ret_val = cl_thread_list_delete_thread_by_id(cl_com_thread_list, 1);
         if (ret_val != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "error shutting down trigger thread", cl_get_error_text(ret_val));
         } else {
            CL_LOG(CL_LOG_INFO, "shutdown trigger thread OK");
         }
         break;
   }

   while ((thread_p = cl_thread_list_get_first_thread(cl_com_thread_list)) != nullptr) {
      CL_LOG(CL_LOG_ERROR, "cleanup of threads did not shutdown all threads ...");
      // a thread that cannot be deleted stays first in the list: stop instead of trying it forever
      const int delete_result = cl_thread_list_delete_thread(cl_com_thread_list, thread_p);
      if (delete_result != CL_RETVAL_OK && cl_thread_list_get_first_thread(cl_com_thread_list) == thread_p) {
         CL_LOG_STR(CL_LOG_ERROR, "cannot delete thread, stopping commlib cleanup of the threads:",
                    cl_get_error_text(delete_result));
         break;
      }
   }

   cl_thread_list_cleanup(&cl_com_thread_list);

   cl_thread_cleanup_global_thread_config_key();

   thread_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cleanup thread list done");


   CL_LOG(CL_LOG_INFO, "cleanup handle list ...");

   /* cleanup global cl_com_handle_list */
   cl_handle_list_cleanup(&cl_com_handle_list);
   handle_list_mutex_lock.unlock();


   CL_LOG(CL_LOG_INFO, "cleanup endpoint list ...");
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   cl_endpoint_list_cleanup(&cl_com_endpoint_list);
   endpoint_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cleanup host list ...");
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   cl_host_list_cleanup(&cl_com_host_list);
   host_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cleanup parameter list ...");
   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   cl_parameter_list_cleanup(&cl_com_parameter_list);
   parameter_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cleanup application error list ...");
   ocs::uti::ScopedMutex error_list_mutex_lock("cl_com_application_error_list_mutex",
                                               &cl_com_application_error_list_mutex);
   cl_application_error_list_cleanup(&cl_com_application_error_list);
   error_list_mutex_lock.unlock();

   CL_LOG(CL_LOG_INFO, "cleanup log list ...");
   /* cleanup global cl_com_log_list */
   ocs::uti::ScopedMutex log_list_mutex_lock("cl_com_log_list_mutex", &cl_com_log_list_mutex);
   if (cl_commlib_debug_resolvable_hosts != nullptr) {
      sge_free(&cl_commlib_debug_resolvable_hosts);
   }
   if (cl_commlib_env_address_from_hostname != nullptr) {
      sge_free(&cl_commlib_env_address_from_hostname);
   }
   if (cl_commlib_debug_unresolvable_hosts != nullptr) {
      sge_free(&cl_commlib_debug_unresolvable_hosts);
   }
   cl_log_list_cleanup(&cl_com_log_list);

   return CL_RETVAL_OK;
}

/*TODO check this function , check locking */
/** @brief Set one of a handle's timeouts by number
 * @param handle the handle
 * @param parameter which timeout
 * @param value the value
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_set_connection_param(cl_com_handle_t *handle, int parameter, int value) {
   if (handle != nullptr) {
      switch (parameter) {
         case HEARD_FROM_TIMEOUT:
            handle->last_heard_from_timeout = value;
            /* add a few seconds to actual HEARD_FROM_TIMEOUT, because we want to be sure that
               qmaster will find the execd when try to send a job at end of HEARD_FROM_TIMEOUT intervall */
            cl_endpoint_list_set_entry_life_time(cl_com_get_endpoint_list(), value + handle->open_connection_timeout);
            break;
      }
   }
   return CL_RETVAL_OK;
}

/*TODO check this function  , check locking*/
/** @brief Read one of a handle's timeouts by number
 * @param handle the handle
 * @param parameter which timeout
 * @param value receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_get_connection_param(cl_com_handle_t *handle, int parameter, int *value) {
   if (handle != nullptr) {
      switch (parameter) {
         case HEARD_FROM_TIMEOUT:
            *value = handle->last_heard_from_timeout;
            break;
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Set a process wide commlib switch
 * @param parameter which switch
 * @param value the value
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_set_global_param(cl_global_settings_params_t parameter, bool value) {
   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   switch (parameter) {
      case CL_COMMLIB_DELAYED_LISTEN: {
         cl_com_global_settings.delayed_listen = value;
         break;
      }
      case CL_COMMLIB_TRUST_CLIENT_HOSTNAME: {
         cl_com_global_settings.trust_client_hostname = value;
         break;
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Read a process wide commlib switch
 * @param parameter which switch
 * @return its value
 */
bool cl_commlib_get_global_param(cl_global_settings_params_t parameter) {
   bool retval = false;
   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   switch (parameter) {
      case CL_COMMLIB_DELAYED_LISTEN: {
         retval = cl_com_global_settings.delayed_listen;
         break;
      }
      case CL_COMMLIB_TRUST_CLIENT_HOSTNAME: {
         retval = cl_com_global_settings.trust_client_hostname;
         break;
      }
   }
   return retval;
}

/** @brief Set the format a client address is derived from
 *
 * Sets the format from which a client address is derived instead of resolving the
 * client's host name. A nullptr or empty format restores plain resolving.
 *
 * The format belongs to the setup of a component and is meant to be set once, before
 * any connection is handled. The getter hands out the stored string itself, which
 * stays valid as long as no later call replaces it.
 *
 * @param format the printf format, or nullptr/empty to resolve names as usual
 * @return #CL_RETVAL_OK
 */
int cl_commlib_set_address_from_hostname(const char *format) {
   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   sge_free(&(cl_com_global_settings.address_from_hostname));
   if (format != nullptr && *format != '\0') {
      cl_com_global_settings.address_from_hostname = strdup(format);
   }
   return CL_RETVAL_OK;
}

/** @brief The format a client address is derived from
 *
 * SGE_ADDRESS_FROM_HOSTNAME wins over the bootstrap file. A client that never reads a
 * bootstrap file can then be pointed at a format, which is what makes the conversion
 * testable on its own, and an installation can be observed with a different format
 * without being reconfigured.
 *
 * @return the format in effect, or nullptr when host names are resolved as usual
 */
const char *cl_commlib_get_address_from_hostname() {
   if (cl_commlib_env_address_from_hostname != nullptr) {
      return cl_commlib_env_address_from_hostname;
   }

   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   const char *retval = cl_com_global_settings.address_from_hostname;
   return retval;
}

/** @brief Install the process wide SSL configuration
 * @param new_config the certificates and keys
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_specify_ssl_configuration(cl_ssl_setup_t *new_config) {
   int ret_val = CL_RETVAL_OK;

   ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
   if (cl_com_ssl_setup_config != nullptr) {
      CL_LOG(CL_LOG_INFO, "resetting ssl setup configuration");
      cl_com_free_ssl_setup(&cl_com_ssl_setup_config);
   } else {
      CL_LOG(CL_LOG_INFO, "setting ssl setup configuration");
   }
   ret_val = cl_com_dup_ssl_setup(&cl_com_ssl_setup_config, new_config);
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_WARNING, "Cannot set ssl setup configuration! Reason:", cl_get_error_text(ret_val));
   }
   ssl_setup_lock.unlock();

   return ret_val;
}

/**
 * @brief Replace the process wide SSL configuration
 *
 * Only the client certificate file is taken over from @p new_config. The update is done while holding
 * cl_com_ssl_setup_mutex; a scoped guard releases it also if an exception leaves the region.
 *
 * @param new_config the new certificates and keys
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if no SSL configuration exists yet
 */
int cl_com_update_ssl_configuration(cl_ssl_setup_t *new_config) {
   int ret_val = CL_RETVAL_OK;

   ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
   if (cl_com_ssl_setup_config != nullptr) {
#if defined(OCS_WITH_OPENSSL)
      CL_LOG(CL_LOG_INFO, "updating ssl setup configuration");
      // update the client certificate
      if (new_config->ssl_client_cert_file != nullptr) {
         sge_free(&cl_com_ssl_setup_config->ssl_client_cert_file);
         cl_com_ssl_setup_config->ssl_client_cert_file = strdup(new_config->ssl_client_cert_file);
      }
      // so far no need to update further properties
#endif
   } else {
      CL_LOG(CL_LOG_WARNING, "ssl configuration does not (yet) exist, cannot update it");
      ret_val = CL_RETVAL_PARAMS;
   }
   ssl_setup_lock.unlock();

   return ret_val;
}

/**
 * @brief Delete the TLS contexts of a commlib handle.
 *
 * Used by the error paths of cl_com_create_handle() and by cl_commlib_shutdown_handle().
 * Contexts that were not created are nullptr and skipped.
 *
 * @param handle the handle whose contexts are deleted, the pointers are set to nullptr
 */
static void cl_com_free_ssl_contexts(cl_com_handle_t *handle) {
#if defined(OCS_WITH_OPENSSL)
   if (handle->ssl_server_context != nullptr) {
      delete handle->ssl_server_context;
      handle->ssl_server_context = nullptr;
   }
   if (handle->ssl_client_context != nullptr) {
      delete handle->ssl_client_context;
      handle->ssl_client_context = nullptr;
   }
#endif
}

/**
 * @brief Create a participant
 *
 * Creates a commlib handle, sets up its lists, its TLS contexts and, depending on cl_com_create_threads,
 * its service, read and write threads, and appends it to cl_com_handle_list. The handle list is locked
 * for the whole setup, cl_com_ssl_setup_mutex inside it while the TLS contexts are created. Both are
 * held by scoped guards, so an exception thrown during the setup does not leave them locked.
 *
 * @param commlib_error       receives the `CL_RETVAL_*` code, may be nullptr
 * @param framework           transport to use
 * @param data_flow_type      stream or message oriented
 * @param service_provider    true to listen for clients
 * @param handle_port         the port to listen on, or to connect to
 * @param tcp_connect_mode    whether outgoing connects use a reserved port
 * @param component_name      our own name, e.g. `"qmaster"`
 * @param component_id        our own id
 * @param select_sec_timeout  how long one `poll()` waits
 * @param select_usec_timeout microseconds added to that
 *
 * @return the new handle, or nullptr - in which case `commlib_error` says why
 */
cl_com_handle_t *cl_com_create_handle(int *commlib_error,
                                      cl_framework_t framework,
                                      cl_xml_connection_type_t data_flow_type,
                                      bool service_provider,
                                      int handle_port,
                                      cl_tcp_connect_t tcp_connect_mode,
                                      const char *component_name, unsigned long component_id,
                                      int select_sec_timeout, int select_usec_timeout) {
   int thread_start_error = 0;
   cl_com_handle_t *new_handle = nullptr;
   int return_value = CL_RETVAL_OK;
   int usec_rest = 0;
   int full_usec_seconds = 0;
   int sec_param = 0;
   char help_buffer[80];
   char *local_hostname = nullptr;
   struct in_addr local_addr;
   cl_handle_list_elem_t *elem = nullptr;
   struct rlimit application_rlimits;

   cl_commlib_check_callback_functions();

   if (cl_com_handle_list == nullptr) {
      CL_LOG(CL_LOG_ERROR, "cl_com_setup_commlib() not called");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      return nullptr;
   }

   if (component_name == nullptr) {
      CL_LOG(CL_LOG_ERROR, "component name is nullptr");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_PARAMS;
      }
      return nullptr;
   }

   if (service_provider && component_id == 0) {
      CL_LOG(CL_LOG_ERROR, "service can't use component id 0");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_PARAMS;
      }
      return nullptr;
   }

   /* first lock handle list */
   cl::RawListLock handle_list_lock(cl_com_handle_list);
   if (!handle_list_lock.ok()) {
      cl_commlib_push_application_error(CL_LOG_ERROR, handle_list_lock.error(), nullptr);
      if (commlib_error) {
         *commlib_error = handle_list_lock.error();
      }
      return nullptr;
   }

   elem = cl_handle_list_get_first_elem(cl_com_handle_list);
   while (elem != nullptr) {
      cl_com_endpoint_t *local_endpoint = elem->handle->local;

      if (local_endpoint->comp_id == component_id) {
         if (strcmp(local_endpoint->comp_name, component_name) == 0) {
            /* we have this handle already in list */
            CL_LOG(CL_LOG_ERROR, "component not unique");
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE, nullptr);
            handle_list_lock.unlock();
            if (commlib_error) {
               *commlib_error = CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE;
            }
            return nullptr;
         }
      }
      elem = cl_handle_list_get_next_elem(elem);
   }

   return_value = cl_com_gethostname(&local_hostname, &local_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(return_value));
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      return nullptr;
   }
   CL_LOG_STR(CL_LOG_INFO, "local host name is", local_hostname);


   new_handle = (cl_com_handle_t *) sge_malloc(sizeof(cl_com_handle_t));
   if (new_handle == nullptr) {
      sge_free(&local_hostname);
      CL_LOG(CL_LOG_ERROR, "malloc() error");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MALLOC, nullptr);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MALLOC;
      }
      return nullptr;
   }

   /* setup the file descriptor list */
   new_handle->file_descriptor_list = nullptr;

   // make sure the ssl_contexts are initialized
#if defined(OCS_WITH_OPENSSL)
   new_handle->ssl_server_context = nullptr;
   new_handle->ssl_client_context = nullptr;
#endif

   /* setup SSL configuration */
   new_handle->ssl_setup = nullptr;
   switch (framework) {
      case CL_CT_UNDEFINED:
      case CL_CT_TCP:
         break;
      case CL_CT_SSL_TLS: {
         ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
         if (cl_com_ssl_setup_config == nullptr) {
            CL_LOG(CL_LOG_ERROR, "use cl_com_specify_ssl_configuration() to specify a ssl configuration");
            sge_free(&local_hostname);
            sge_free(&new_handle);
            handle_list_lock.unlock();
            if (commlib_error) {
               *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
            }
            ssl_setup_lock.unlock();
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
            return nullptr;
         }
#if defined(OCS_WITH_OPENSSL)
         DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
         std::string cert_path{cl_com_ssl_setup_config->ssl_server_cert_file};
         std::string key_path{cl_com_ssl_setup_config->ssl_server_key_file};
         std::string client_cert_path{cl_com_ssl_setup_config->ssl_client_cert_file};
         std::string client_key_path{}; // we don't need a client key file
         // We first create the server context if required.
         // This will either create a certificate and key on the fly (qrsh),
         // or create a certificate and a key file if they do not exist.
         if (service_provider) {
            if (!cert_path.empty() && !key_path.empty()) {
               // sge_qmaster or sge_execd
               new_handle->ssl_server_context = ocs::uti::OpenSSL::OpenSSLContext::create(true, cert_path, key_path, &dstr_error, false);
            } else {
               // qrsh
               new_handle->ssl_server_context = ocs::uti::OpenSSL::OpenSSLContext::create(&dstr_error);
            }
            if (new_handle->ssl_server_context == nullptr) {
               sge_free(&local_hostname);
               sge_free(&new_handle);
               handle_list_lock.unlock();
               if (commlib_error) {
                  *commlib_error = CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT;
               }
               ssl_setup_lock.unlock();
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, sge_dstring_get_string(&dstr_error));
               return nullptr;
            }
         }
         if (!client_cert_path.empty()) {
            new_handle->ssl_client_context = ocs::uti::OpenSSL::OpenSSLContext::create(false, client_cert_path, client_key_path, &dstr_error, false);
            if (new_handle->ssl_client_context == nullptr && cl_com_ssl_setup_config->needs_client_cert) {
               sge_free(&local_hostname);
               cl_com_free_ssl_contexts(new_handle);
               sge_free(&new_handle);
               handle_list_lock.unlock();
               if (commlib_error) {
                  *commlib_error = CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT;
               }
               ssl_setup_lock.unlock();
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT,
                                                 sge_dstring_get_string(&dstr_error));
               return nullptr;
            }
         }
         ssl_setup_lock.unlock();
         break;
#endif
      }
   }

   usec_rest = select_usec_timeout % 1000000;           /* usec parameter for select should not be > 1000000 !!!*/
   full_usec_seconds = select_usec_timeout / 1000000;   /* full seconds from timeout_val_usec parameter */
   sec_param = select_sec_timeout +
               full_usec_seconds;  /* add full seconds from usec parameter to timeout_val_sec parameter */



   new_handle->local = nullptr;
   new_handle->tcp_connect_mode = tcp_connect_mode;

   new_handle->debug_client_setup = nullptr;
   if ((return_value = cl_com_create_debug_client_setup(&(new_handle->debug_client_setup), CL_DEBUG_CLIENT_OFF, true,
                                                        0)) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "can't setup debug client structure");
      sge_free(&local_hostname);
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
      return nullptr;
   }

   new_handle->messages_ready_for_read = 0;
   new_handle->messages_ready_mutex = nullptr;
   new_handle->connection_list_mutex = nullptr;
   new_handle->connection_list = nullptr;
   new_handle->received_message_queue = nullptr;
   new_handle->send_message_queue = nullptr;
   new_handle->next_free_client_id = 1;
   new_handle->service_handler = nullptr;
   new_handle->framework = framework;
   new_handle->data_flow_type = data_flow_type;
   new_handle->service_provider = service_provider;
   if (new_handle->service_provider) {
      /* we are service provider */
      new_handle->connect_port = 0;
      if (handle_port == 0) {
         new_handle->service_port = 0;
         CL_LOG(CL_LOG_WARNING, "no port specified, using next free port");
      } else {
         new_handle->service_port = handle_port;
      }
   } else {
      /* we are client, use port for connect */
      new_handle->connect_port = handle_port;
      new_handle->service_port = 0;
   }
   new_handle->connection_timeout = CL_DEFINE_CLIENT_CONNECTION_LIFETIME;
   new_handle->last_heard_from_timeout = CL_DEFINE_CLIENT_CONNECTION_LIFETIME; /* don't use should be removed */
   new_handle->read_timeout = CL_DEFINE_READ_TIMEOUT;
   new_handle->write_timeout = CL_DEFINE_WRITE_TIMEOUT;
   new_handle->open_connection_timeout = CL_DEFINE_GET_CLIENT_CONNECTION_DATA_TIMEOUT;
   new_handle->close_connection_timeout = CL_DEFINE_DELETE_MESSAGES_TIMEOUT_AFTER_CCRM;
   new_handle->acknowledge_timeout = CL_DEFINE_ACK_TIMEOUT;
   new_handle->message_timeout = CL_DEFINE_MESSAGE_TIMEOUT;
   new_handle->select_sec_timeout = sec_param;
   new_handle->select_usec_timeout = usec_rest;
   new_handle->synchron_receive_timeout = CL_DEFINE_SYNCHRON_RECEIVE_TIMEOUT;  /* default from old commlib */
   new_handle->do_shutdown = 0;  /* no shutdown till now */
   new_handle->max_connection_count_reached = false;
   new_handle->max_connection_count_found_connection_to_close = false;
   new_handle->allowed_host_list = nullptr;

   new_handle->auto_close_mode = CL_CM_AC_DISABLED;

   /* CS-2375: max_open_connections is derived from the *soft* RLIMIT_NOFILE
    * below. A daemon (qmaster/execd) that inherited a low soft limit (e.g. 1024)
    * would then refuse connections under a large fan-in - e.g. a massively
    * parallel tight-integration job opening hundreds of connections to one execd
    * at once - even though a much larger hard limit is available. Raise the soft
    * limit to the hard limit first (always permitted without privileges) so we
    * use the full descriptor headroom the OS allows. */
   if (getrlimit(RLIMIT_NOFILE, &application_rlimits) == 0 &&
       application_rlimits.rlim_cur < application_rlimits.rlim_max) {
      struct rlimit raised_nofile = application_rlimits;
      raised_nofile.rlim_cur = raised_nofile.rlim_max;
      if (setrlimit(RLIMIT_NOFILE, &raised_nofile) == 0) {
         CL_LOG_INT(CL_LOG_INFO, "raised RLIMIT_NOFILE soft limit to hard limit:",
                    (int) raised_nofile.rlim_cur);
      }
   }

   getrlimit(RLIMIT_NOFILE, &application_rlimits);

   new_handle->max_open_connections = (unsigned long) application_rlimits.rlim_cur;

   if (new_handle->max_open_connections < 32) {
      CL_LOG_INT(CL_LOG_ERROR, "too few file descriptors:", (int) new_handle->max_open_connections);
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_TO_LESS_FILEDESCRIPTORS;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_TO_LESS_FILEDESCRIPTORS, nullptr);
      return nullptr;
   }
   CL_LOG_INT(CL_LOG_INFO, "max file descriptors on this system    :", (int) new_handle->max_open_connections);

   new_handle->max_open_connections = new_handle->max_open_connections - 20;

   CL_LOG_INT(CL_LOG_INFO, "max. used descriptors for communication:", (int) new_handle->max_open_connections);

   new_handle->max_con_close_mode = CL_ON_MAX_COUNT_OFF;
   new_handle->app_condition = nullptr;
   new_handle->read_condition = nullptr;
   new_handle->write_condition = nullptr;
   new_handle->service_thread = nullptr;
   new_handle->read_thread = nullptr;
   new_handle->write_thread = nullptr;


   new_handle->statistic = (cl_com_handle_statistic_t *) sge_malloc(sizeof(cl_com_handle_statistic_t));
   if (new_handle->statistic == nullptr) {
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MALLOC;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MALLOC, nullptr);
      return nullptr;
   }
   memset(new_handle->statistic, 0, sizeof(cl_com_handle_statistic_t));

   /* init time structures with current system time */
   gettimeofday(&(new_handle->statistic->last_update), nullptr);
   gettimeofday(&(new_handle->start_time), nullptr);
   gettimeofday(&(new_handle->last_message_queue_cleanup_time), nullptr);
   gettimeofday(&(new_handle->last_statistic_update_time), nullptr);
   gettimeofday(&(new_handle->last_trigger_work_time), nullptr);

   new_handle->messages_ready_mutex = (pthread_mutex_t *) sge_malloc(sizeof(pthread_mutex_t));
   if (new_handle->messages_ready_mutex == nullptr) {
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MALLOC;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MALLOC, nullptr);
      return nullptr;
   }

   new_handle->connection_list_mutex = (pthread_mutex_t *) sge_malloc(sizeof(pthread_mutex_t));
   if (new_handle->connection_list_mutex == nullptr) {
      sge_free(&(new_handle->messages_ready_mutex));
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MALLOC;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MALLOC, nullptr);
      return nullptr;
   }


   if (pthread_mutex_init(new_handle->messages_ready_mutex, nullptr) != 0) {
      int mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      sge_free(&(new_handle->connection_list_mutex));
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MUTEX_ERROR;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MUTEX_ERROR, nullptr);
      return nullptr;
   }

   if (pthread_mutex_init(new_handle->connection_list_mutex, nullptr) != 0) {
      int mutex_ret_val;
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MUTEX_ERROR;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MUTEX_ERROR, nullptr);
      return nullptr;
   }

   new_handle->local = cl_com_create_endpoint(local_hostname, component_name, component_id, &local_addr);
   if (new_handle->local == nullptr) {
      int mutex_ret_val;
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MALLOC;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MALLOC, nullptr);
      return nullptr;
   }

   if ((return_value = cl_app_message_queue_setup(&(new_handle->send_message_queue), "send message queue", 1)) !=
       CL_RETVAL_OK) {
      int mutex_ret_val;
      cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
      cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
      cl_com_free_endpoint(&(new_handle->local));
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      return nullptr;
   }

   if ((return_value = cl_app_message_queue_setup(&(new_handle->received_message_queue), "received message queue",
                                                  1)) != CL_RETVAL_OK) {
      int mutex_ret_val;
      cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
      cl_com_free_endpoint(&(new_handle->local));
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      return nullptr;
   }

   if ((return_value = cl_connection_list_setup(&(new_handle->connection_list), "connection list", 1, true)) !=
       CL_RETVAL_OK) {
      int mutex_ret_val;
      cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
      cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
      cl_connection_list_cleanup(&(new_handle->connection_list));
      cl_com_free_endpoint(&(new_handle->local));
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      return nullptr;
   }

   if ((return_value = cl_string_list_setup(&(new_handle->allowed_host_list), "allowed host list")) != CL_RETVAL_OK) {
      int mutex_ret_val;

      cl_string_list_cleanup(&(new_handle->allowed_host_list));
      cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
      cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
      cl_connection_list_cleanup(&(new_handle->connection_list));
      cl_com_free_endpoint(&(new_handle->local));
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      sge_free(&local_hostname);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      return nullptr;
   }

   /* local host name not needed anymore */
   sge_free(&local_hostname);

   if (new_handle->service_provider) {
      /* create service */
      cl_com_connection_t *new_con = nullptr;

      CL_LOG(CL_LOG_INFO, "creating service ...");
      return_value = cl_com_setup_connection(new_handle, &new_con);

      if (return_value != CL_RETVAL_OK) {
         int mutex_ret_val;
         cl_com_close_connection(&new_con);
         cl_string_list_cleanup(&(new_handle->allowed_host_list));
         cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
         cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
         cl_connection_list_cleanup(&(new_handle->connection_list));
         cl_com_free_endpoint(&(new_handle->local));
         mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
         if (mutex_ret_val != EBUSY) {
            sge_free(&(new_handle->connection_list_mutex));
         }
         mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
         if (mutex_ret_val != EBUSY) {
            sge_free(&(new_handle->messages_ready_mutex));
         }
         cl_com_free_handle_statistic(&(new_handle->statistic));
         cl_com_free_ssl_contexts(new_handle);
         sge_free(&new_handle);
         handle_list_lock.unlock();
         if (commlib_error) {
            *commlib_error = return_value;
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
         return nullptr;
      }

      /* autoclose is not used for service connection */
      new_con->data_flow_type = CL_CM_CT_STREAM;
      new_con->auto_close_type = CL_CM_AC_UNDEFINED;
      new_con->handler = new_handle;

      return_value = cl_com_connection_request_handler_setup(new_con, new_handle->local);
      if (return_value != CL_RETVAL_OK) {
         int mutex_ret_val;
         cl_com_connection_request_handler_cleanup(new_con);
         cl_com_close_connection(&new_con);
         cl_string_list_cleanup(&(new_handle->allowed_host_list));
         cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
         cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
         cl_connection_list_cleanup(&(new_handle->connection_list));
         cl_com_free_endpoint(&(new_handle->local));
         mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
         if (mutex_ret_val != EBUSY) {
            sge_free(&(new_handle->connection_list_mutex));
         }
         mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
         if (mutex_ret_val != EBUSY) {
            sge_free(&(new_handle->messages_ready_mutex));
         }
         cl_com_free_handle_statistic(&(new_handle->statistic));

         cl_com_free_debug_client_setup(&(new_handle->debug_client_setup));

         cl_com_free_ssl_setup(&(new_handle->ssl_setup));

         cl_com_free_ssl_contexts(new_handle);
         sge_free(&new_handle);
         handle_list_lock.unlock();
         if (commlib_error) {
            *commlib_error = return_value;
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
         return nullptr;
      }

      new_handle->service_handler = new_con;


      /* Set handle service port, when we use random port */
      if (new_handle->service_port == 0) {
         int service_port = 0;
         if (cl_com_connection_get_service_port(new_con, &service_port) == CL_RETVAL_OK) {
            new_handle->service_port = service_port;
         }
      }
   }

   /* create handle thread */
   thread_start_error = 0;
   switch (cl_com_create_threads) {
      case CL_NO_THREAD: {
         CL_LOG(CL_LOG_INFO, "no threads enabled");
         break;
      }
      case CL_RW_THREAD: {
         CL_LOG(CL_LOG_INFO, "creating read condition ...");
         return_value = cl_thread_create_thread_condition(&(new_handle->read_condition));
         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not setup read condition");
            thread_start_error = 1;
            break;
         }

         CL_LOG(CL_LOG_INFO, "creating application read condition ...");
         return_value = cl_thread_create_thread_condition(&(new_handle->app_condition));
         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not setup application read condition");
            thread_start_error = 1;
            break;
         }

         CL_LOG(CL_LOG_INFO, "creating write condition ...");
         return_value = cl_thread_create_thread_condition(&(new_handle->write_condition));
         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not setup write condition");
            thread_start_error = 1;
            break;
         }


         CL_LOG(CL_LOG_INFO, "starting handle service thread ...");
         snprintf(help_buffer, 80, "%s_service", new_handle->local->comp_name);
         {
            sigset_t old_sigmask;
            sge_thread_block_all_signals(&old_sigmask);

            return_value = cl_thread_list_create_thread(cl_com_thread_list,
                                                        &(new_handle->service_thread),
                                                        cl_com_log_list,
                                                        help_buffer, 2, cl_com_handle_service_thread, nullptr,
                                                        (void *) new_handle, CL_TT_COMMLIB);

            pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
         }

         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not start handle service thread");
            thread_start_error = 1;
            break;
         }

         CL_LOG(CL_LOG_INFO, "starting handle read thread ...");
         snprintf(help_buffer, 80, "%s_read", new_handle->local->comp_name);

         {
            sigset_t old_sigmask;
            cl_com_thread_data_t *thread_data = nullptr;
            thread_data = (cl_com_thread_data_t *) sge_malloc(sizeof(cl_com_thread_data_t));
            if (thread_data == nullptr) {
               return_value = CL_RETVAL_MALLOC;
            } else {
               cl_com_poll_t *poll_handle = (cl_com_poll_t *) sge_malloc(sizeof(cl_com_poll_t));
               if (poll_handle == nullptr) {
                  return_value = CL_RETVAL_MALLOC;
                  sge_free(&thread_data);
                  thread_data = nullptr;
               } else {
                  memset(poll_handle, 0, sizeof(cl_com_poll_t));
                  thread_data->poll_handle = poll_handle;
               }
               thread_data->handle = new_handle;
            }

            if (return_value == CL_RETVAL_OK) {
               sge_thread_block_all_signals(&old_sigmask);

               return_value = cl_thread_list_create_thread(cl_com_thread_list,
                                                           &(new_handle->read_thread),
                                                           cl_com_log_list,
                                                           help_buffer, 3, cl_com_handle_read_thread,
                                                           cl_thread_read_write_thread_cleanup_function,
                                                           (void *) thread_data, CL_TT_COMMLIB);
               pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
            }
         }

         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not start handle read thread");
            thread_start_error = 1;
            break;
         }

         CL_LOG(CL_LOG_INFO, "starting handle write thread ...");
         snprintf(help_buffer, 80, "%s_write", new_handle->local->comp_name);

         {
            sigset_t old_sigmask;
            cl_com_thread_data_t *thread_data = nullptr;
            thread_data = (cl_com_thread_data_t *) sge_malloc(sizeof(cl_com_thread_data_t));
            if (thread_data == nullptr) {
               return_value = CL_RETVAL_MALLOC;
            } else {
               cl_com_poll_t *poll_handle = (cl_com_poll_t *) sge_malloc(sizeof(cl_com_poll_t));
               if (poll_handle == nullptr) {
                  return_value = CL_RETVAL_MALLOC;
                  sge_free(&thread_data);
                  thread_data = nullptr;
               } else {
                  memset(poll_handle, 0, sizeof(cl_com_poll_t));
                  thread_data->poll_handle = poll_handle;
               }
               thread_data->handle = new_handle;
            }

            if (return_value == CL_RETVAL_OK) {
               sge_thread_block_all_signals(&old_sigmask);

               return_value = cl_thread_list_create_thread(cl_com_thread_list,
                                                           &(new_handle->write_thread),
                                                           cl_com_log_list,
                                                           help_buffer, 2, cl_com_handle_write_thread,
                                                           cl_thread_read_write_thread_cleanup_function,
                                                           (void *) thread_data, CL_TT_COMMLIB);
               pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
            }
         }

         if (return_value != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "could not start handle write thread");
            thread_start_error = 1;
            break;
         }
         break;
      }
   }
   /*
    * Do NOT touch return_value, it contains information about
    * thread start up errors !
    */
   if (thread_start_error != 0) {
      int mutex_ret_val;
      if (new_handle->service_handler != nullptr) {
         cl_com_connection_request_handler_cleanup(new_handle->service_handler);
         cl_com_close_connection(&(new_handle->service_handler));
      }
      cl_connection_list_cleanup(&(new_handle->connection_list));
      cl_app_message_queue_cleanup(&(new_handle->send_message_queue));
      cl_app_message_queue_cleanup(&(new_handle->received_message_queue));
      cl_string_list_cleanup(&(new_handle->allowed_host_list));
      cl_com_free_endpoint(&(new_handle->local));
      mutex_ret_val = pthread_mutex_destroy(new_handle->connection_list_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->connection_list_mutex));
      }
      mutex_ret_val = pthread_mutex_destroy(new_handle->messages_ready_mutex);
      if (mutex_ret_val != EBUSY) {
         sge_free(&(new_handle->messages_ready_mutex));
      }
      cl_com_free_handle_statistic(&(new_handle->statistic));
      cl_com_free_ssl_contexts(new_handle);
      sge_free(&new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      return nullptr;
   }
   cl_handle_list_append_handle(cl_com_handle_list, new_handle, 0);
   handle_list_lock.unlock();
   CL_LOG(CL_LOG_INFO, "new handle created");
   if (commlib_error) {
      *commlib_error = CL_RETVAL_OK;
   }
   return new_handle;
}

#if defined(OCS_WITH_OPENSSL)
/** @brief Has this handle's client context been renewed since last asked?
 * @param handle the handle
 * @return true when it was renewed
 */
bool cl_commlib_handle_ssl_client_context_refreshed(cl_com_handle_t *handle) {
   bool ret = false;

   if (handle->ssl_client_context != nullptr) {
      ret = handle->ssl_client_context->is_cert_file_updated();
   }

   return ret;
}

/** @brief Rebuild this handle's SSL client context from the current configuration
 * @param handle the handle
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_handle_update_ssl_client_context(cl_com_handle_t *handle) {
   int return_value = CL_RETVAL_OK;

   DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
   // we have an updated client cert file in the ssl setup
   std::string client_cert_path{cl_com_ssl_setup_config->ssl_client_cert_file};
   std::string client_key_path{}; // we don't need a client key file

   // create a new client context
   ocs::uti::OpenSSL::OpenSSLContext *new_context = nullptr;
   if (!client_cert_path.empty()) {
      new_context = ocs::uti::OpenSSL::OpenSSLContext::create(false, client_cert_path, client_key_path, &dstr_error, false);

      if (new_context == nullptr) {
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, sge_dstring_get_string(&dstr_error));
      } else {
         // if we have a new context, replace the old one by it
         if (handle->ssl_client_context != nullptr) {
            ocs::uti::OpenSSL::OpenSSLContext::mark_context_for_deletion(handle->ssl_client_context);
         }
         handle->ssl_client_context = new_context;
      }
   }

   return return_value;
}
#endif

/**
 * @brief Delete the write, read and service thread of a commlib handle
 *
 * The handle threads trigger each other with cl_thread_trigger_event(). A thread must not be
 * cleaned up and freed while another handle thread can still trigger it, therefore all threads
 * are first removed from the thread list, cancelled and joined, and only then their settings are
 * cleaned up and freed. The thread list is locked by a scoped guard only while the threads are removed from it.
 * When the thread list cannot be locked, the threads are still shut down and joined, and the lock is tried once
 * more to remove them; should that fail too, they stay in the list and their settings are not freed, so the list
 * does not point to freed memory. The lock error is returned.
 *
 * @param handle the commlib handle whose threads are deleted
 * @return CL_RETVAL_OK or the error of the first thread that could not be joined or cleaned up
 */
static int cl_commlib_delete_handle_threads(cl_com_handle_t *handle) {
   cl_thread_settings_t *threads[] = {handle->write_thread, handle->read_thread, handle->service_thread};
   int ret_val = CL_RETVAL_OK;

   // other threads use these pointers, reset them before the threads are shut down
   handle->write_thread = nullptr;
   handle->read_thread = nullptr;
   handle->service_thread = nullptr;

   cl::RawListLock thread_list_lock(cl_com_thread_list);
   bool removed_from_list = thread_list_lock.ok();
   if (removed_from_list) {
      for (cl_thread_settings_t *thread : threads) {
         if (thread != nullptr) {
            cl_thread_list_delete_thread_from_list(cl_com_thread_list, thread);
         }
      }
      thread_list_lock.unlock();
   } else {
      CL_LOG_STR(CL_LOG_ERROR, "cannot lock thread list, handle threads are not freed:",
                 cl_get_error_text(thread_list_lock.error()));
      ret_val = thread_list_lock.error();
   }

   for (cl_thread_settings_t *thread : threads) {
      if (thread != nullptr) {
         cl_thread_shutdown(thread);
      }
   }
   for (cl_thread_settings_t *thread : threads) {
      if (thread != nullptr) {
         int ret = cl_thread_join(thread);
         if (ret != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "error joining handle thread", cl_get_error_text(ret));
            if (ret_val == CL_RETVAL_OK) {
               ret_val = ret;
            }
         }
      }
   }

   // the joined threads must leave the list, or a later cl_thread_list_delete_thread() joins them again
   if (!removed_from_list && thread_list_lock.lock() == CL_RETVAL_OK) {
      for (cl_thread_settings_t *thread : threads) {
         if (thread != nullptr) {
            cl_thread_list_delete_thread_from_list(cl_com_thread_list, thread);
         }
      }
      thread_list_lock.unlock();
      removed_from_list = true;
   }

   // all handle threads have terminated, none of them can trigger another one any more
   for (cl_thread_settings_t *thread : threads) {
      if (thread != nullptr && removed_from_list) {
         int ret = cl_thread_cleanup(thread);
         if (ret != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "error cleaning up handle thread", cl_get_error_text(ret));
            if (ret_val == CL_RETVAL_OK) {
               ret_val = ret;
            }
         }
         free(thread);
      }
   }

   return ret_val;
}

static bool debug_commlib_shutdown = getenv("SGE_DEBUG_COMMLIB_SHUTDOWN") != nullptr;
/** @brief Shut a handle down and release it
 *
 * @param handle the handle
 * @param return_for_messages return #CL_RETVAL_MESSAGE_IN_BUFFER instead of
 *        shutting down when messages are still unread, so the application can
 *        drain them first
 *
 * The handle list is locked by a scoped guard until the handle is removed from it; the connection list, the send
 * message queue and the messages ready mutex are held by guards only around the regions that use them, and
 * none of them is held when the lists of the handle are freed. If the handle list or the send message queue
 * cannot be locked, nothing is shut down and the lock error is returned. If the connection list cannot be locked,
 * the function stops waiting for the connections, as after the shutdown timeout, and goes on with the shutdown.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_shutdown_handle(cl_com_handle_t *handle, bool return_for_messages) {
   struct timeval now;
   bool connection_list_empty = false;
   bool trigger_write = false;
   cl_app_message_queue_elem_t *mq_elem = nullptr;
   int mq_return_value = CL_RETVAL_OK;
   int ret_val;

   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (cl_com_handle_list == nullptr) {
      CL_LOG(CL_LOG_ERROR, "cl_com_setup_commlib() not called");
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock handle_list_lock(cl_com_handle_list);
   if (!handle_list_lock.ok()) {
      // nothing is changed yet, the handle stays usable
      return handle_list_lock.error();
   }

   CL_LOG(CL_LOG_INFO, "shutting down handle ...");
   if (handle->do_shutdown == 0) {
      /* wait for connection close response message from each connection */
      /* get current timeout time */
      gettimeofday(&now, nullptr);
      handle->shutdown_timeout = now.tv_sec + handle->acknowledge_timeout + handle->close_connection_timeout;
   }

   /* flush send message queue */
   cl::RawListLock send_queue_lock(handle->send_message_queue);
   if (!send_queue_lock.ok()) {
      // the handle is not shut down yet, it stays usable
      return send_queue_lock.error();
   }
   while ((mq_elem = cl_app_message_queue_get_first_elem(handle->send_message_queue)) != nullptr) {
      CL_LOG(CL_LOG_INFO, "flushing send message queue ...");

      mq_return_value = cl_commlib_append_message_to_connection(handle, mq_elem->snd_destination,
                                                                mq_elem->snd_ack_type, std::move(mq_elem->snd_data),
                                                                mq_elem->snd_response_mid, mq_elem->snd_tag,
                                                                nullptr);
      /* remove queue entries */
      cl_raw_list_remove_elem(handle->send_message_queue, mq_elem->raw_elem);
      if (mq_return_value != CL_RETVAL_OK) {
         CL_LOG_STR(CL_LOG_ERROR, "can't send message:", cl_get_error_text(mq_return_value));
         // a payload that was not taken goes with the element
      }
      cl_com_free_endpoint(&(mq_elem->snd_destination));
      ocs::uti::destroy(mq_elem);
   }
   send_queue_lock.unlock();

   if (return_for_messages) {
      handle->do_shutdown = 1; /* stop accepting new connections , don't delete any messages */
   } else {
      handle->do_shutdown = 2; /* stop accepting new connections , return not handled response messages in cl_commlib_receive_message() */
   }

   /* wait for empty connection list */
   while (!connection_list_empty) {
      bool have_message_connections = false;
      connection_list_empty = true;
      trigger_write = false;

      cl::RawListLock connection_list_lock(handle->connection_list);
      if (!connection_list_lock.ok()) {
         // the connections cannot be watched: stop waiting for them, as after the shutdown timeout
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list, not waiting for the connections to close:",
                    cl_get_error_text(connection_list_lock.error()));
         break;
      }
      cl_connection_list_elem_t *elem = cl_connection_list_get_first_elem(handle->connection_list);
      while (elem != nullptr) {
         connection_list_empty = false;
         if (elem->connection->data_flow_type == CL_CM_CT_MESSAGE) {
            have_message_connections = true;
            /*
             * Send connection close message to connection
             */
            if (elem->connection->connection_state == CL_CONNECTED &&
                elem->connection->connection_sub_state == CL_COM_WORK) {
               cl_commlib_send_ccm_message(elem->connection);
               trigger_write = true;
               elem->connection->connection_sub_state = CL_COM_SENDING_CCM;
            }

            CL_LOG_STR(CL_LOG_INFO, "wait for connection removal, current state is",
                       cl_com_get_connection_state(elem->connection));
            CL_LOG_STR(CL_LOG_INFO, "wait for connection removal, current sub state is",
                       cl_com_get_connection_sub_state(elem->connection));
         }
         elem = cl_connection_list_get_next_elem(elem);
      }
      connection_list_lock.unlock();


      /*
       * If there are still connections, trigger read/write of messages and
       * return for messages (if return_for_messages is set)
       */
      if (!connection_list_empty) {
         int return_value = CL_RETVAL_OK;

         /* still waiting for messages */
         switch (cl_com_create_threads) {
            case CL_NO_THREAD: {
               ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
               if (handle->messages_ready_for_read != 0) {
                  messages_ready_lock.unlock();
                  /* return for messages */
                  if (return_for_messages) {
                     handle_list_lock.unlock();
                     CL_LOG(CL_LOG_INFO, "delivering MESSAGES");
                     return CL_RETVAL_MESSAGE_IN_BUFFER;
                  } else {
                     /* delete messages */
                     cl_com_message_t *message = nullptr;
                     cl_com_endpoint_t *sender = nullptr;
                     /*
                      * cl_commlib_receive_message() can be called inside of cl_commlib_shutdown_handle()
                      * because cl_commlib_shutdown_handle() is called from application context.
                      *
                      */
                     cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
                     if (message != nullptr) {
                        CL_LOG(CL_LOG_WARNING, "deleting message");
                        cl_com_free_message(&message);
                     }
                     if (sender != nullptr) {
                        CL_LOG_STR(CL_LOG_WARNING, "deleted message from:", sender->comp_host);
                        cl_com_free_endpoint(&sender);
                     }
                  }
               } else {
                  messages_ready_lock.unlock();
               }
               cl_commlib_trigger(handle, 1);
               break;
            }
            case CL_RW_THREAD: {
               if (trigger_write) {
                  cl_thread_trigger_event(handle->write_thread);
               }

               ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
               if (handle->messages_ready_for_read != 0) {
                  messages_ready_lock.unlock();

                  if (return_for_messages) {
                     /* return for messages */
                     handle_list_lock.unlock();
                     CL_LOG(CL_LOG_ERROR, "delivering MESSAGES");
                     return CL_RETVAL_MESSAGE_IN_BUFFER;
                  } else {
                     /* delete messages */
                     cl_com_message_t *message = nullptr;
                     cl_com_endpoint_t *sender = nullptr;
                     cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
                     if (message != nullptr) {
                        CL_LOG(CL_LOG_WARNING, "deleting message");
                        cl_com_free_message(&message);
                     }
                     if (sender != nullptr) {
                        CL_LOG_STR(CL_LOG_WARNING, "deleted message from:", sender->comp_host);
                        cl_com_free_endpoint(&sender);
                     }
                  }

               } else {
                  messages_ready_lock.unlock();
               }

               CL_LOG(CL_LOG_INFO, "APPLICATION WAITING for CCRM");
               // @todo CS-980 Do we really want to wait for the CCRM?
               // If there is a single client not responding, we will wait for the shutdown timeout (2 minutes)
               return_value = cl_thread_wait_for_thread_condition(handle->read_condition,
                                                                  handle->select_sec_timeout,
                                                                  handle->select_usec_timeout);
               if (return_value == CL_RETVAL_CONDITION_WAIT_TIMEOUT) {
                  CL_LOG(CL_LOG_WARNING, "APPLICATION GOT CONDITION WAIT TIMEOUT WHILE WAITING FOR CCRM");
               }
               break;
            }
         }

         /* shutdown stream connections when there are no more message connections */
         if (connection_list_lock.lock() != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list, not waiting for the connections to close:",
                       cl_get_error_text(connection_list_lock.error()));
            break;
         }
         elem = cl_connection_list_get_first_elem(handle->connection_list);
         while (elem) {
            connection_list_empty = false;
            if (elem->connection->data_flow_type == CL_CM_CT_STREAM) {
               if (!have_message_connections) {
                  /* close stream connections after message connections */

                  if (handle->debug_client_setup->dc_mode != CL_DEBUG_CLIENT_OFF) {
                     /* don't close STREAM connection when there are debug clients
                     and debug data list is not empty */

                     // a debug list that cannot be locked counts as not empty: the connection stays open
                     cl::RawListLock debug_list_lock(handle->debug_client_setup->dc_debug_list);
                     if (debug_list_lock.ok() &&
                         cl_raw_list_get_elem_count(handle->debug_client_setup->dc_debug_list) == 0) {
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     /* debug clients are not connected, just close stream connections */
                     elem->connection->connection_state = CL_CLOSING;
                     elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               }
            }
            elem = cl_connection_list_get_next_elem(elem);
         }
         connection_list_lock.unlock();

         cl_commlib_handle_debug_clients(handle, true);
      }

      /*
       * check timeouts
       */
      gettimeofday(&now, nullptr);
      if (handle->shutdown_timeout <= now.tv_sec || cl_com_get_ignore_timeouts_flag()) {
         CL_LOG(CL_LOG_ERROR, "got timeout while waiting for close response message");
         break;
      }
   }

   /* ok now we shut down the handle */
   CL_LOG(CL_LOG_INFO, "shutdown of handle");

   /* remove handle from list */
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list:", cl_get_error_text(connection_list_lock.error()));
   }
   cl_connection_list_elem_t *elem =
      connection_list_lock.ok() ? cl_connection_list_get_first_elem(handle->connection_list) : nullptr;
   if (elem != nullptr) {
      CL_LOG(CL_LOG_WARNING, "######### connection list is not empty ##########");
      CL_LOG(CL_LOG_WARNING, "This means some clients are not correctly shutdown");
   }
   connection_list_lock.unlock();

   ret_val = cl_handle_list_remove_handle(cl_com_handle_list, handle, 0);
   handle_list_lock.unlock();


   /* only shutdown handle if handle was removed from list */
   if (ret_val == CL_RETVAL_OK) {
      /* delete handle thread */
      switch (cl_com_create_threads) {
         case CL_NO_THREAD: {
            CL_LOG(CL_LOG_INFO, "no threads enabled");
            break;
         }
         case CL_RW_THREAD: {
            CL_LOG(CL_LOG_INFO, "shutdown handle threads ...");
            ret_val = cl_commlib_delete_handle_threads(handle);
            if (ret_val != CL_RETVAL_OK) {
               CL_LOG_STR(CL_LOG_ERROR, "error shutting down handle threads", cl_get_error_text(ret_val));
            } else {
               CL_LOG(CL_LOG_INFO, "shutdown handle threads OK");
            }

            /* all threads are down, deleteing condition variables */
            CL_LOG(CL_LOG_INFO, "shutdown handle write condition ...");
            ret_val = cl_thread_delete_thread_condition(&(handle->write_condition));
            if (ret_val != CL_RETVAL_OK) {
               CL_LOG_STR(CL_LOG_ERROR, "error shutting down handle write condition", cl_get_error_text(ret_val));
            } else {
               CL_LOG(CL_LOG_INFO, "shutdown handle write condition OK");
            }

            CL_LOG(CL_LOG_INFO, "shutdown handle application read condition ...");
            ret_val = cl_thread_delete_thread_condition(&(handle->app_condition));
            if (ret_val != CL_RETVAL_OK) {
               CL_LOG_STR(CL_LOG_ERROR, "error shutting down handle application read condition",
                          cl_get_error_text(ret_val));
            } else {
               CL_LOG(CL_LOG_INFO, "shutdown handle application read condition OK");
            }

            CL_LOG(CL_LOG_INFO, "shutdown handle read condition ...");
            ret_val = cl_thread_delete_thread_condition(&(handle->read_condition));
            if (ret_val != CL_RETVAL_OK) {
               CL_LOG_STR(CL_LOG_ERROR, "error shutting down handle read condition", cl_get_error_text(ret_val));
            } else {
               CL_LOG(CL_LOG_INFO, "shutdown handle read condition OK");
            }
            break;
         }
      }

      /* cleanup all connection list entries */
      if (connection_list_lock.lock() != CL_RETVAL_OK) {
         // the connections are not closed: the cleanup of the list below refuses a non-empty list and leaks it
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list, connections are not closed:",
                    cl_get_error_text(connection_list_lock.error()));
      }

      /* mark each connection to close */
      elem = connection_list_lock.owns_lock() ? cl_connection_list_get_first_elem(handle->connection_list) : nullptr;
      while (elem) {
         elem->connection->connection_state = CL_CLOSING;
         elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
         elem = cl_connection_list_get_next_elem(elem);
      }
      connection_list_lock.unlock();

      cl_connection_list_destroy_connections_to_close(handle);

      /* shutdown of service */
      if (handle->service_provider) {
         cl_com_connection_request_handler_cleanup(handle->service_handler);
         cl_com_close_connection(&(handle->service_handler));
      }

      cl_app_message_queue_cleanup(&(handle->send_message_queue));
      cl_app_message_queue_cleanup(&(handle->received_message_queue));
      cl_connection_list_cleanup(&(handle->connection_list));
      cl_com_free_endpoint(&(handle->local));

      cl_string_list_cleanup(&(handle->allowed_host_list));

      if (handle->messages_ready_mutex != nullptr) {
         if (pthread_mutex_destroy(handle->messages_ready_mutex) != EBUSY) {
            sge_free(&(handle->messages_ready_mutex));
         }
      }
      if (handle->connection_list_mutex != nullptr) {
         if (pthread_mutex_destroy(handle->connection_list_mutex) != EBUSY) {
            sge_free(&(handle->connection_list_mutex));
         }
      }
      cl_com_free_handle_statistic(&(handle->statistic));

      cl_com_free_debug_client_setup(&(handle->debug_client_setup));

      cl_com_free_ssl_setup(&(handle->ssl_setup));

      cl_com_free_ssl_contexts(handle);

      cl_fd_list_cleanup(&(handle->file_descriptor_list));

      sge_free(&handle);

      return CL_RETVAL_OK;
   }

   return ret_val;
}

/** @brief Create a connection object for this handle's framework
 * @param handle the handle
 * @param connection receives the new connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_connection(cl_com_handle_t *handle, cl_com_connection_t **connection) {
   int ret_val = CL_RETVAL_HANDLE_NOT_FOUND;
   if (handle != nullptr) {
      switch (handle->framework) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            ret_val = cl_com_tcp_setup_connection(handle,
                                                  connection,
                                                  handle->service_port,
                                                  handle->connect_port,
                                                  handle->data_flow_type,
                                                  handle->auto_close_mode,
                                                  handle->framework,
                                                  CL_CM_DF_BIN, handle->tcp_connect_mode);
            break;
         }
         case CL_CT_UNDEFINED: {
            ret_val = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
   }
   return ret_val;
}

/** @brief Whether connections this handle opens may be closed by the service
 * @param handle the handle
 * @param mode the setting
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_auto_close_mode(cl_com_handle_t *handle, cl_xml_connection_autoclose_t mode) {
   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   handle->auto_close_mode = mode;
   switch (mode) {
      case CL_CM_AC_ENABLED:
         CL_LOG(CL_LOG_INFO, "auto close mode is enabled");
         break;
      case CL_CM_AC_DISABLED:
         CL_LOG(CL_LOG_INFO, "auto close mode is disabled");
         break;
      default:
         CL_LOG(CL_LOG_INFO, "unexpeced auto close mode");
   }
   return CL_RETVAL_OK;
}

/** @brief Read that setting
 * @param handle the handle
 * @param mode receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_auto_close_mode(cl_com_handle_t *handle, cl_xml_connection_autoclose_t *mode) {
   if (handle == nullptr || mode == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   *mode = handle->auto_close_mode;
   return CL_RETVAL_OK;
}

/** @brief What to do when the connection limit is reached
 * @param handle the handle
 * @param mode the behaviour
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_max_connection_close_mode(cl_com_handle_t *handle, cl_max_count_t mode) {

   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   handle->max_connection_count_reached = false;
   handle->max_con_close_mode = mode;
   return CL_RETVAL_OK;
}

/** @brief Read that behaviour
 * @param handle the handle
 * @param mode receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_max_connection_close_mode(cl_com_handle_t *handle, cl_max_count_t *mode) {
   if (handle == nullptr || mode == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   *mode = handle->max_con_close_mode;
   return CL_RETVAL_OK;
}

/** @brief How many connections this handle accepts at once
 *
 * The connection list is locked by a scoped guard while the limit is set.
 *
 * @param handle the handle
 * @param value the limit
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_max_connections(cl_com_handle_t *handle, unsigned long value) {
   if (handle == nullptr || value < 1 || handle->connection_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      CL_LOG(CL_LOG_ERROR, "could not lock connection list");
      return CL_RETVAL_LOCK_ERROR;
   }
   CL_LOG_INT(CL_LOG_INFO, "setting max. connection count to ", (int) value);
   handle->max_open_connections = value;
   return CL_RETVAL_OK;
}

/** @brief Read the connection limit
 * @param handle the handle
 * @param value receives the limit
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_max_connections(cl_com_handle_t *handle, unsigned long *value) {
   if (handle == nullptr || value == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *value = handle->max_open_connections;
   return CL_RETVAL_OK;
}

/** @brief Find an existing handle by the name it was created under
 *
 * The handle list is locked by a scoped guard while it is searched; an unlock error gives nullptr.
 *
 * @param component_name the name
 * @param component_id the id; 0 matches the first handle of that name
 * @return the handle, or nullptr
 */
cl_com_handle_t *cl_com_get_handle(const char *component_name, unsigned long component_id) {
   cl_handle_list_elem_t *elem = nullptr;
   cl_com_handle_t *ret_handle = nullptr;

   if (cl_com_handle_list == nullptr) {
      return nullptr;
   }

   if (component_name == nullptr) {
      CL_LOG(CL_LOG_WARNING, "cl_com_get_handle() - parameter error");
      return nullptr;
   }

   /* lock list */
   cl::RawListLock handle_list_lock(cl_com_handle_list);
   if (!handle_list_lock.ok()) {
      CL_LOG(CL_LOG_WARNING, "cl_com_get_handle() - lock error");
      return nullptr;
   }

   CL_LOG_STR(CL_LOG_INFO, "try to find handle for", component_name);
   if (component_id != 0) {
      CL_LOG_INT(CL_LOG_INFO, "handle must have id", (int) component_id);
   } else {
      CL_LOG(CL_LOG_INFO, "ignoring component_id");
   }
   elem = cl_handle_list_get_first_elem(cl_com_handle_list);
   while (elem != nullptr) {
      cl_com_handle_t *handle = elem->handle;

      /* if component id is zero, we just search for the name */
      if (handle->local->comp_id == component_id || component_id == 0) {
         if (strcmp(handle->local->comp_name, component_name) == 0) {
            if (ret_handle != nullptr) {
               CL_LOG(CL_LOG_ERROR, "cl_com_get_handle() - found more than one handle");
            } else {
               ret_handle = handle;
            }
         }
      }
      elem = cl_handle_list_get_next_elem(elem);
   }

   /* unlock list */
   if (handle_list_lock.unlock() != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_WARNING, "cl_com_get_handle() - unlock error");
      return nullptr;
   }

   if (ret_handle == nullptr) {
      CL_LOG(CL_LOG_INFO, "cl_com_get_handle() - handle not found");
   }
   return ret_handle;
}

/** @brief Which thread mode the commlib was set up in
 * @return the mode passed to #cl_com_setup_commlib
 */
cl_thread_mode_t cl_commlib_get_thread_state() {
   return cl_com_create_threads;
}

/** @brief Point the commlib at a host alias file
 * @param alias_file path to the file
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_alias_file(const char *alias_file) {
   int ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;

   if (alias_file == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (cl_com_host_list != nullptr) {
      ret_val = cl_host_list_set_alias_file(cl_com_get_host_list(), alias_file);
   }

   return ret_val;
}

/** @brief Set the times of the host name cache of the commlib
 *
 * See cl_host_list_set_times() for the rules. A time of 0 keeps the current one.
 *
 * @param entry_life_time      life time of an entry in seconds
 * @param entry_update_time    time after which an entry is resolved again, in seconds
 * @param entry_reresolve_time time after which an entry that could not be resolved is resolved
 *                             again, in seconds
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS if the times do not fit together,
 *         CL_RETVAL_NO_FRAMEWORK_INIT if the commlib is not set up
 */
int cl_com_set_host_list_times(unsigned long entry_life_time, unsigned long entry_update_time,
                               unsigned long entry_reresolve_time) {
   int ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;

   if (cl_com_host_list != nullptr) {
      ret_val = cl_host_list_set_times(cl_com_get_host_list(), entry_life_time, entry_update_time,
                                       entry_reresolve_time);
   }

   return ret_val;
}

/** @brief Force the alias file to be read again on next use
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 *
 * @note No caller in the daemons today, and the matching cache of CS-2680
 *       relies on that: a host admitted by a host group matcher is remembered
 *       under the name the alias file produced. Whoever gives this function a
 *       caller **must** also invalidate the matching cache of every host group,
 *       or it keeps conferring on the basis of a name handling that no longer
 *       applies.
 */
int cl_com_set_alias_file_dirty() {
   int ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;

   if (cl_com_host_list != nullptr) {
      ret_val = cl_host_list_set_alias_file_dirty(cl_com_get_host_list());
   }

   return ret_val;

}

/** @brief Add one host alias
 * @param local_resolved_name the name this host really has
 * @param alias_name the name to accept for it as well
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_append_host_alias(char *local_resolved_name, char *alias_name) {
   int ret_val = CL_RETVAL_OK;
   cl_host_list_data_t *ldata = nullptr;

   if (local_resolved_name == nullptr || alias_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ldata = cl_host_list_get_data(cl_com_get_host_list());
   if (ldata == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }
   ret_val = cl_host_alias_list_append_host(ldata->host_alias_list, local_resolved_name, alias_name, 1);
   if (ret_val == CL_RETVAL_OK) {
      CL_LOG(CL_LOG_INFO, "added host alias:");
      CL_LOG_STR(CL_LOG_INFO, "local resolved name:", local_resolved_name);
      CL_LOG_STR(CL_LOG_INFO, "aliased name       :", alias_name);
   }
   return ret_val;
}

/** @brief Remove one host alias
 *
 * The host alias list is locked by a scoped guard while it is searched.
 *
 * @param alias_name the alias
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_host_alias(char *alias_name) {
   int ret_val = CL_RETVAL_OK;
   cl_host_list_data_t *ldata = nullptr;
   cl_host_alias_list_elem_t *elem = nullptr;
   if (alias_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ldata = cl_host_list_get_data(cl_com_get_host_list());
   if (ldata == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   cl::RawListLock alias_list_lock(ldata->host_alias_list);
   if (!alias_list_lock.ok()) {
      return alias_list_lock.error();
   }
   elem = cl_host_alias_list_get_first_elem(ldata->host_alias_list);
   while (elem) {
      if (strcmp(elem->alias_name, alias_name) == 0) {
         CL_LOG(CL_LOG_INFO, "removing host alias:");
         CL_LOG_STR(CL_LOG_INFO, "local resolved name:", elem->local_resolved_hostname);
         CL_LOG_STR(CL_LOG_INFO, "aliased name       :", elem->alias_name);

         ret_val = cl_host_alias_list_remove_host(ldata->host_alias_list, elem, 0);
         alias_list_lock.unlock();
         if (ret_val != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "error removing host alias");
         }
         return ret_val;
      }
      elem = cl_host_alias_list_get_next_elem(elem);
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief Record where a component can be reached, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param comp_port the port it listens on
 * @param autoclose whether its connections may be closed to make room
 * @param is_static true for an entry that must not be forgotten again
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_append_known_endpoint_from_name(char *unresolved_comp_host,
                                       const char *comp_name,
                                       unsigned long comp_id,
                                       int comp_port,
                                       cl_xml_connection_autoclose_t autoclose,
                                       bool is_static) {
   int retval;
   char *resolved_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t *endpoint = nullptr;

   if (unresolved_comp_host == nullptr || comp_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   retval = cl_com_cached_gethostbyname(unresolved_comp_host, &resolved_hostname, &in_addr, nullptr, nullptr);
   if (retval != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", unresolved_comp_host);
      return retval;
   }

   endpoint = cl_com_create_endpoint(resolved_hostname, comp_name, comp_id, &in_addr);
   if (endpoint == nullptr) {
      sge_free(&resolved_hostname);
      return CL_RETVAL_MALLOC;
   }

   retval = cl_com_append_known_endpoint(endpoint, comp_port, autoclose, is_static);

   sge_free(&resolved_hostname);
   cl_com_free_endpoint(&endpoint);

   return retval;
}

/** @brief Record where a component can be reached
 * @param endpoint the endpoint
 * @param service_port the port it listens on
 * @param autoclose whether its connections may be closed to make room
 * @param is_static true for an entry that must not be forgotten again
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_append_known_endpoint(cl_com_endpoint_t *endpoint, int service_port, cl_xml_connection_autoclose_t autoclose,
                                 bool is_static) {
   return cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(), endpoint, service_port, autoclose, is_static);
}

/** @brief Forget a recorded endpoint
 * @param endpoint the endpoint
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_known_endpoint(cl_com_endpoint_t *endpoint) {
   return cl_endpoint_list_undefine_endpoint(cl_com_get_endpoint_list(), endpoint);
}

/** @brief The recorded autoclose mode of an endpoint
 * @param endpoint the endpoint
 * @param auto_close_mode receives the mode
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_get_known_endpoint_autoclose_mode(cl_com_endpoint_t *endpoint, cl_xml_connection_autoclose_t *auto_close_mode) {
   return cl_endpoint_list_get_autoclose_mode(cl_com_get_endpoint_list(), endpoint, auto_close_mode);

}

/** @brief The recorded port of an endpoint
 * @param endpoint the endpoint
 * @param service_port receives the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_known_endpoint_port(cl_com_endpoint_t *endpoint, int *service_port) {
   return cl_endpoint_list_get_service_port(cl_com_get_endpoint_list(), endpoint, service_port);
}

/** @brief Forget a recorded endpoint, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_remove_known_endpoint_from_name(const char *unresolved_comp_host, const char *comp_name, unsigned long comp_id) {
   int ret_val = CL_RETVAL_PARAMS;

   char *resolved_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t *endpoint = nullptr;

   if (unresolved_comp_host == nullptr || comp_name == nullptr) {
      return ret_val;
   }

   ret_val = cl_com_cached_gethostbyname(unresolved_comp_host, &resolved_hostname, &in_addr, nullptr, nullptr);
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", unresolved_comp_host);
      return ret_val;
   }

   endpoint = cl_com_create_endpoint(resolved_hostname, comp_name, comp_id, &in_addr);
   if (endpoint == nullptr) {
      sge_free(&resolved_hostname);
      return CL_RETVAL_MALLOC;
   }

   ret_val = cl_com_remove_known_endpoint(endpoint);

   sge_free(&resolved_hostname);
   cl_com_free_endpoint(&endpoint);

   return ret_val;
}

/** @brief The recorded autoclose mode of a component, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param auto_close_mode receives the mode
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_get_known_endpoint_autoclose_mode_from_name(char *unresolved_comp_host, const char *comp_name, unsigned long comp_id,
                                                   cl_xml_connection_autoclose_t *auto_close_mode) {
   int retval = CL_RETVAL_PARAMS;

   char *resolved_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t *endpoint = nullptr;

   if (unresolved_comp_host == nullptr || comp_name == nullptr) {
      return retval;
   }

   retval = cl_com_cached_gethostbyname(unresolved_comp_host, &resolved_hostname, &in_addr, nullptr, nullptr);
   if (retval != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", unresolved_comp_host);
      return retval;
   }

   endpoint = cl_com_create_endpoint(resolved_hostname, comp_name, comp_id, &in_addr);
   if (endpoint == nullptr) {
      sge_free(&resolved_hostname);
      return CL_RETVAL_MALLOC;
   }

   retval = cl_com_get_known_endpoint_autoclose_mode(endpoint, auto_close_mode);

   sge_free(&resolved_hostname);
   cl_com_free_endpoint(&endpoint);

   return retval;
}

/** @brief The recorded port of a component, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param service_port receives the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_known_endpoint_port_from_name(char *unresolved_comp_host, const char *comp_name, unsigned long comp_id,
                                             int *service_port) {
   int retval = CL_RETVAL_OK;

   char *resolved_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t *endpoint = nullptr;

   if (unresolved_comp_host == nullptr || comp_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   retval = cl_com_cached_gethostbyname(unresolved_comp_host, &resolved_hostname, &in_addr, nullptr, nullptr);
   if (retval != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", unresolved_comp_host);
      return retval;
   }

   endpoint = cl_com_create_endpoint(resolved_hostname, comp_name, comp_id, &in_addr);
   if (endpoint == nullptr) {
      sge_free(&resolved_hostname);
      return CL_RETVAL_MALLOC;
   }

   retval = cl_com_get_known_endpoint_port(endpoint, service_port);

   sge_free(&resolved_hostname);
   cl_com_free_endpoint(&endpoint);

   return retval;
}

/** @brief The descriptors this handle is using
 *
 * cl_com_handle_list_mutex, the handle list and the connection list are held by scoped guards while the
 * descriptors are collected.
 *
 * @param handle the handle
 * @param fdArrayBack receives the array; the caller frees it
 * @param fdCountBack receives how many
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_handle_fds(cl_com_handle_t *handle, int **fdArrayBack, unsigned long *fdCountBack) {
   int fd = -1;
   int handle_fd = -1;
   unsigned long fd_count = 0;
   int *fd_array = nullptr;
   unsigned long fdArrayIndex = 0;
   int ret_val = CL_RETVAL_UNKNOWN;
   cl_connection_list_elem_t *elem = nullptr;
   cl_com_connection_t *connection = nullptr;

   if (handle == nullptr || fdArrayBack == nullptr || fdCountBack == nullptr || *fdArrayBack != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *fdCountBack = 0;

   /* lock handle list mutex */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);

   if (cl_com_handle_list == nullptr) {
      handle_list_mutex_lock.unlock();
      CL_LOG(CL_LOG_ERROR, "cl_com_setup_commlib() not called");
      return CL_RETVAL_PARAMS;
   }

   /* first lock handle list */
   cl::RawListLock handle_list_lock(cl_com_handle_list);
   if (!handle_list_lock.ok()) {
      return handle_list_lock.error();
   }

   if (handle->service_handler != nullptr) {
      if (cl_com_connection_get_fd(handle->service_handler, &handle_fd) == CL_RETVAL_OK) {
         CL_LOG_INT(CL_LOG_INFO, "service handle port: ", handle_fd);
         fd_count++;
         ret_val = CL_RETVAL_OK;
      }
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      return connection_list_lock.error();
   }

   fd_count += cl_raw_list_get_elem_count(handle->connection_list);
   if (fd_count > 0) {
      fd_array = (int *) sge_malloc(sizeof(int) * fd_count);
      if (fd_array == nullptr) {
         return CL_RETVAL_MALLOC;
      }
   }

   if (handle_fd != -1) {
      if (fdArrayIndex < fd_count) {
         CL_LOG_INT(CL_LOG_INFO, "adding service handle port fd: ", handle_fd);
         fd_array[fdArrayIndex] = handle_fd;
         fdArrayIndex++;
      }
   }

   elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (elem) {
      connection = elem->connection;
      if (cl_com_connection_get_fd(connection, &fd) == CL_RETVAL_OK) {
         if (fdArrayIndex < fd_count) {
            CL_LOG_INT(CL_LOG_INFO, "adding fd for connection: ", fd);
            fd_array[fdArrayIndex] = fd;
            fdArrayIndex++;
         }
         ret_val = CL_RETVAL_OK;
      }
      elem = cl_connection_list_get_next_elem(elem);
   }
   connection_list_lock.unlock();
   handle_list_lock.unlock();
   handle_list_mutex_lock.unlock();

   if (fdArrayIndex == 0) {
      if (fd_array != nullptr) {
         sge_free(&fd_array);
      }
      ret_val = CL_RETVAL_UNKNOWN;
   }

   *fdCountBack = fdArrayIndex;
   *fdArrayBack = fd_array;

   return ret_val;
}

/** @brief The port this handle listens on
 * @param handle the handle
 * @param port receives the port, 0 when this is not a service
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_service_port(cl_com_handle_t *handle, int *port) {
   if (handle == nullptr || port == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (!handle->service_provider) {
      CL_LOG(CL_LOG_WARNING, "no service running");
      *port = -1;
      return CL_RETVAL_UNKNOWN;
   }

   if (handle->service_handler == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no service handler found");
      *port = -1;
      return CL_RETVAL_UNKNOWN;
   }

   return cl_com_connection_get_service_port(handle->service_handler, port);
}

/** @brief How long a synchronous receive waits
 * @param handle the handle
 * @param timeout seconds
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_synchron_receive_timeout(cl_com_handle_t *handle, int timeout) {
   if (handle == nullptr || timeout <= 0) {
      CL_LOG(CL_LOG_ERROR, "error setting synchron receive timeout");
      return CL_RETVAL_PARAMS;
   }
   CL_LOG_INT(CL_LOG_INFO, "setting synchron receive timeout to", (int) timeout);
   handle->synchron_receive_timeout = timeout;
   return CL_RETVAL_OK;
}

/** @brief The port this handle connects to
 * @param handle the handle
 * @param port receives the port, 0 when this is a service
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_connect_port(cl_com_handle_t *handle, int *port) {
   if (handle == nullptr || port == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (handle->connect_port > 0) {
      *port = handle->connect_port;
      return CL_RETVAL_OK;
   }

   return CL_RETVAL_UNKNOWN;
}

/** @brief Allow a host to connect to this service
 *
 * While the list is empty every host may connect; the first entry turns it
 * into a whitelist.
 *
 * @param handle the handle
 * @param hostname the host to allow
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_add_allowed_host(cl_com_handle_t *handle, char *hostname) {
   int retval = CL_RETVAL_OK;
   char *resolved_name = nullptr;

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no handle specified");
      return CL_RETVAL_PARAMS;
   }
   if (hostname == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no host specified");
      return CL_RETVAL_PARAMS;
   }
   retval = cl_com_cached_gethostbyname(hostname, &resolved_name, nullptr, nullptr, nullptr);
   if (retval != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", hostname);
      return retval;
   }
   sge_free(&resolved_name);
   retval = cl_string_list_append_string(handle->allowed_host_list, hostname, 1);
   if (retval != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_WARNING, "could not add host to allowed host list:", hostname);
   } else {
      CL_LOG_STR(CL_LOG_INFO, "added host to allowed host list:", hostname);
   }
   return retval;
}

/** @brief Take a host off the whitelist
 * @param handle the handle
 * @param hostname the host
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_allowed_host(cl_com_handle_t *handle, char *hostname) {
   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no handle specified");
      return CL_RETVAL_PARAMS;
   }
   if (hostname == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no host specified");
      return CL_RETVAL_PARAMS;
   }
   return cl_string_list_remove_string(handle->allowed_host_list, hostname, 1);
}

/** @brief Let the commlib do its work
 *
 * In #CL_NO_THREAD mode this is the only thing that moves data - it has to be
 * called from the application's main loop. In #CL_RW_THREAD mode the commlib's
 * own threads do the work and this only waits. The messages ready mutex is held by a scoped guard only while
 * the number of ready messages is checked, not during the wait.
 *
 * @param handle the handle
 * @param synchron block until something happens, rather than returning at once
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_trigger(cl_com_handle_t *handle, int synchron) {

   cl_commlib_check_callback_functions();

   if (handle != nullptr) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            return cl_com_trigger(handle, synchron);
         case CL_RW_THREAD: {
            int ret_val = CL_RETVAL_OK;
            /* application has nothing to do, wait for next message */
            ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
            if (handle->messages_ready_for_read == 0 && synchron == 1) {
               CL_LOG(CL_LOG_INFO, "NO MESSAGES to READ, WAITING ...");
               messages_ready_lock.unlock();
               ret_val = cl_thread_wait_for_thread_condition(handle->app_condition,
                                                             handle->select_sec_timeout,
                                                             handle->select_usec_timeout);
            } else {
               messages_ready_lock.unlock();
            }
            if (ret_val != CL_RETVAL_OK) {
               return ret_val;
            }
            return CL_RETVAL_THREADS_ENABLED;
         }
      }
   }
   return CL_RETVAL_PARAMS;
}

/**
 * @brief Call the callback functions of the external file descriptors that are ready
 *
 * The file descriptor list is locked by a scoped guard while it is walked; a descriptor whose callback fails is
 * unregistered.
 *
 * @param handle the handle the descriptors belong to
 * @param mode which readiness counts: reading, writing or both
 * @return true if at least one callback was called successfully
 */
static bool cl_com_trigger_external_fds(cl_com_handle_t *handle, cl_select_method_t mode) {
   bool retval = false;

   if (handle->file_descriptor_list != nullptr) {
      cl_fd_list_elem_t *fd;
      cl::RawListLock fd_list_lock(handle->file_descriptor_list);
      if (!fd_list_lock.ok()) {
         // no callback is called in this round
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock file descriptor list:", cl_get_error_text(fd_list_lock.error()));
         return false;
      }
      fd = cl_fd_list_get_first_elem(handle->file_descriptor_list);
      while (fd) {
         bool read = fd->data->read_ready;
         bool write = fd->data->write_ready;
         switch (mode) {
            case CL_RW_SELECT: {
               read &= true;
               write &= true;
               break;
            }
            case CL_R_SELECT: {
               read &= true;
               write &= false;
               break;
            }
            case CL_W_SELECT: {
               read &= false;
               write &= true;
               if (!write && fd->data->ready_for_writing)
                  CL_LOG(CL_LOG_INFO, "fd seems not to be ready, yet");
               break;
            }
         }
         if (read || (write & fd->data->ready_for_writing)) {
            /* reset ready_for_writing flag after writing */
            bool written = false;
            if (fd->data->ready_for_writing & write) {
               fd->data->ready_for_writing = false;
               written = true;
            }

            if (fd->data->callback(fd->data->fd, read, write, fd->data->user_data, 0) != CL_RETVAL_OK) {
               cl_fd_list_elem_t *fd_temp = fd;
               fd = cl_fd_list_get_next_elem(fd);
               cl_fd_list_unregister_fd(handle->file_descriptor_list, fd_temp, 0);
               continue;
            }
            /* trigger */
            if (written) {
               cl_thread_trigger_thread_condition(handle->app_condition, 1);
            }
            retval = true;
         }
         fd = cl_fd_list_get_next_elem(fd);
      }
   }

   return retval;
}

/**
 * @brief Do one round of the commlib work without commlib threads
 *
 * Used in CL_NO_THREAD mode, where it must be called permanently to get data into the data structures and
 * lists: refreshes the caches, polls, reads and writes the connections and accepts new ones. The connection list
 * is locked by a scoped guard while the connections are read and written.
 *
 * @param handle the handle
 * @param synchron 1 to wait in poll() for the select timeout of the handle, else return at once
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a handle, the lock error if the connection list cannot be
 *         locked, else the result of the poll
 */
static int cl_com_trigger(cl_com_handle_t *handle, int synchron) {
   cl_connection_list_elem_t *elem = nullptr;

   struct timeval now;
   int retval = CL_RETVAL_OK;
   char tmp_string[1024];
   bool ignore_timeouts = false;
   cl_com_poll_t poll_handle;
   memset(&poll_handle, 0, sizeof(cl_com_poll_t));

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no handle specified");
      return CL_RETVAL_PARAMS;
   }

   /* when threads enabled: this is done by cl_com_trigger_thread() - OK */
   cl_com_host_list_refresh(cl_com_get_host_list());
   cl_com_endpoint_list_refresh(cl_com_get_endpoint_list());

   /* remove broken connections */
   /* when threads enabled: this is done by cl_com_handle_service_thread() - OK */
   cl_connection_list_destroy_connections_to_close(handle);

   /* Do the work which is due once a second. It is tracked with a timestamp of its own, and
    * not with statistic->last_update: that one is set whenever a qping client asks for the
    * statistics, which "qping -i 1" does every second. The work below would then be skipped
    * every time, so a debug client would never be served and a "qping -dump" would stay
    * silent until the server shut down (CS-2915).
    */
   gettimeofday(&now, nullptr);
   if (handle->last_trigger_work_time.tv_sec != now.tv_sec) {
      handle->last_trigger_work_time.tv_sec = now.tv_sec;
      handle->last_trigger_work_time.tv_usec = now.tv_usec;
      cl_commlib_calculate_statistic(handle, false, 1); /* do not force update */
      cl_commlib_handle_debug_clients(handle, true);
      cl_commlib_app_message_queue_cleanup(handle); /* do message queue cleanup only every second */
   }

   /* check number of connections */
   cl_commlib_check_connection_count(handle);

   /* do virtual select */
   if (synchron == 1) {
      retval = cl_com_open_connection_request_handler(&poll_handle, handle, handle->select_sec_timeout,
                                                      handle->select_usec_timeout, CL_RW_SELECT);
   } else {
      retval = cl_com_open_connection_request_handler(&poll_handle, handle, 0, 0, CL_RW_SELECT);
   }
   cl_com_free_poll_array(&poll_handle);

   ignore_timeouts = cl_com_get_ignore_timeouts_flag();

   /* read / write messages */
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      // no connection is read or written in this round
      return connection_list_lock.error();
   }

   elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (elem) {

      if (elem->connection->connection_state == CL_DISCONNECTED) {
         /* open connection if there are messages to send */
         if (cl_raw_list_get_elem_count(elem->connection->send_message_list) > 0) {
            CL_LOG(CL_LOG_INFO, "setting connection state to CL_OPENING");
            elem->connection->connection_state = CL_OPENING;
         }
      }

      if (elem->connection->connection_state == CL_OPENING) {
         int return_value;
         /* trigger connect */

         if (elem->connection->data_read_flag == CL_COM_DATA_READY ||
             (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
              elem->connection->data_write_flag == CL_COM_DATA_READY)) {

            return_value = cl_com_open_connection(elem->connection, handle->open_connection_timeout, nullptr, nullptr);

            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts || return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                  CL_LOG_STR(CL_LOG_ERROR, "could not open connection:", cl_get_error_text(return_value));
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         } else {
            /* check timeouts */
            if (elem->connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->read_buffer_timeout_time || ignore_timeouts) {
                  CL_LOG(CL_LOG_ERROR, "read timeout for connection opening");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (elem->connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->write_buffer_timeout_time || ignore_timeouts) {
                  CL_LOG(CL_LOG_ERROR, "write timeout for connection opening");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (elem->connection->connection_state == CL_ACCEPTING) {
         int return_value;
         if (elem->connection->data_read_flag == CL_COM_DATA_READY ||
             (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
              elem->connection->data_write_flag == CL_COM_DATA_READY)) {

            return_value = cl_com_connection_complete_accept(elem->connection, handle->open_connection_timeout);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  CL_LOG_STR(CL_LOG_ERROR, "connection accept error:", cl_get_error_text(return_value));
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            } else {
               elem->connection->connection_state = CL_CONNECTING;
               elem->connection->connection_sub_state = CL_COM_READ_INIT;
               elem->connection->data_read_flag = CL_COM_DATA_NOT_READY;
            }
         } else {
            /* check timeouts */
            if (elem->connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->read_buffer_timeout_time) {
                  CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (elem->connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->write_buffer_timeout_time) {
                  CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (elem->connection->connection_state == CL_CONNECTING) {
         int return_value;
         if (elem->connection->data_read_flag == CL_COM_DATA_READY ||
             (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
              elem->connection->data_write_flag == CL_COM_DATA_READY)) {
            return_value = cl_com_connection_complete_request(handle->connection_list, elem,
                                                              handle->open_connection_timeout, CL_RW_SELECT);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  CL_LOG_STR(CL_LOG_ERROR, "connection establish error:", cl_get_error_text(return_value));
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (elem->connection->connection_state == CL_CONNECTED) {
               cl_commlib_finish_request_completeness(elem->connection);
               /* connection is now in connect state, do select before next reading */
               elem->connection->data_read_flag = CL_COM_DATA_NOT_READY;
            }
         } else {
            /* check timeouts */
            if (elem->connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->read_buffer_timeout_time ||
                   ignore_timeouts) {
                  CL_LOG(CL_LOG_ERROR, "read timeout for connection completion");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (elem->connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->write_buffer_timeout_time ||
                   ignore_timeouts) {
                  CL_LOG(CL_LOG_ERROR, "write timeout for connection completion");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (elem->connection->connection_state == CL_CONNECTED) {
         /* check ack timeouts */
         int return_value = cl_commlib_handle_connection_ack_timeouts(elem->connection);

         if (elem->connection->data_read_flag == CL_COM_DATA_READY &&
             elem->connection->connection_sub_state != CL_COM_DONE) {
            return_value = cl_commlib_handle_connection_read(elem->connection);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  CL_LOG_STR(CL_LOG_ERROR, "read from connection: setting close flag! Reason:",
                             cl_get_error_text(return_value));
                  snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                           elem->connection->remote->comp_host,
                           elem->connection->remote->comp_name,
                           elem->connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, return_value, tmp_string);
               }
            }
         } else {
            /* check timeouts */
            if (elem->connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->read_buffer_timeout_time) {
                  CL_LOG(CL_LOG_ERROR, "connection read timeout");
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (elem->connection->connection_sub_state == CL_COM_DONE &&
                elem->connection->data_read_flag == CL_COM_DATA_READY) {
               CL_LOG_STR_STR_INT(CL_LOG_INFO,
                                  "connection_sub_state is CL_COM_DONE - will not read from:",
                                  elem->connection->remote->comp_host,
                                  elem->connection->remote->comp_name,
                                  (int) elem->connection->remote->comp_id);
            }
         }
         cl_com_handle_ccm_process(elem->connection);
      }

      if (elem->connection->connection_state == CL_CONNECTED) {
         int return_value = CL_RETVAL_OK;
         if (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
             elem->connection->data_write_flag == CL_COM_DATA_READY &&
             elem->connection->connection_sub_state != CL_COM_DONE) {
            return_value = cl_commlib_handle_connection_write(elem->connection);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  CL_LOG_STR(CL_LOG_ERROR, "write to connection: setting close flag! Reason:",
                             cl_get_error_text(return_value));
                  snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                           elem->connection->remote->comp_host,
                           elem->connection->remote->comp_name,
                           elem->connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, return_value, tmp_string);
               }
            }
         } else {
            /* check timeouts */
            if (elem->connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= elem->connection->write_buffer_timeout_time) {
                  CL_LOG(CL_LOG_ERROR, "write timeout for connected endpoint");
                  snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                           elem->connection->remote->comp_host,
                           elem->connection->remote->comp_name,
                           elem->connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SEND_TIMEOUT, tmp_string);
                  elem->connection->connection_state = CL_CLOSING;
                  elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
         cl_com_handle_ccm_process(elem->connection);
      }
      elem = cl_connection_list_get_next_elem(elem);
   }

   /* now take list entry and add it at the end if there are more connections */
   /* this must be done in order to NOT prefer the first connection in list */
   if (cl_raw_list_get_elem_count(handle->connection_list) > 1) {
      elem = cl_connection_list_get_first_elem(handle->connection_list);
      cl_raw_list_dechain_elem(handle->connection_list, elem->raw_elem);
      cl_raw_list_append_dechained_elem(handle->connection_list, elem->raw_elem);
   }

   connection_list_lock.unlock();

   /* look for read/write_ready external file descriptors and call their callback functions */
   cl_com_trigger_external_fds(handle, CL_RW_SELECT);

   /* when threads enabled: this is done by cl_com_handle_service_thread() */
   if (handle->service_provider &&
       handle->service_handler->data_read_flag == CL_COM_DATA_READY) {

      /* new connection requests */
      cl_com_connection_t *new_con = nullptr;
      cl_com_connection_request_handler(handle->service_handler, &new_con);

      if (new_con != nullptr) {
         handle->statistic->new_connections = handle->statistic->new_connections + 1;
         new_con->handler = handle->service_handler->handler;
         CL_LOG(CL_LOG_INFO, "adding new client");
         new_con->read_buffer_timeout_time = now.tv_sec + handle->open_connection_timeout;
         if (const int append_ret = cl_connection_list_append_connection(handle->connection_list, new_con, 1);
             append_ret != CL_RETVAL_OK) {
            // not in the list, so nothing else closes the accepted connection (CS-3347)
            CL_LOG_STR(CL_LOG_ERROR, "can't add new client connection into connection list:",
                       cl_get_error_text(append_ret));
            cl_com_close_connection(&new_con);
         }
         new_con = nullptr;
      }
   }

   return retval;
}

/**
 * @brief Read data of a connection and handle what was received
 *
 * The connection list must be locked by the caller. For a stream connection the data goes to the received message
 * list directly (debug client commands are handled here). For a message connection the messages ready mutex and
 * the received message queue of the handler and the received message list of the connection are held by scoped
 * guards (lock order: mutex, queue, list) until the message is complete or the read is incomplete; protocol
 * messages (SIM, SIRM, AM, CCM, CCRM) are handled after the guards released their locks.
 *
 * @param connection the connection to read from
 * @return CL_RETVAL_OK, CL_RETVAL_UNCOMPLETE_READ if the message is not complete yet, else a `CL_RETVAL_*` code
 */
static int cl_commlib_handle_connection_read(cl_com_connection_t *connection) {
   cl_com_message_t *message = nullptr;
   cl_message_list_elem_t *message_list_element = nullptr;
   unsigned long size = 0;
   int return_value = CL_RETVAL_OK;
   int connect_port = 0;
   struct timeval now;
   bool new_message_for_queue = false;

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (connection->data_flow_type == CL_CM_CT_STREAM) {
      bool is_debug_client = false;

      if (connection->remote != nullptr) {
         if (connection->remote->comp_name != nullptr) {
            if (strcmp(connection->remote->comp_name, CL_COM_DEBUG_CLIENT_NAME) == 0) {
               is_debug_client = true;
            }
         }
      }

      if (is_debug_client) {
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
         return_value = cl_com_read(connection, &(connection->data_read_buffer[connection->data_read_buffer_pos]),
                                    connection->data_buffer_size - connection->data_read_buffer_pos, &size);
         connection->read_buffer_timeout_time = 0;

         if (return_value != CL_RETVAL_OK && return_value != CL_RETVAL_UNCOMPLETE_READ) {
            return return_value;
         }

         connection->data_read_buffer_pos += size;


         while (connection->data_read_buffer_pos > 0) {
            int unparsed_string_start = -1;
            for (unsigned long pos = 0; pos < connection->data_read_buffer_pos; pos++) {
               if (connection->data_read_buffer[pos] == 0) {
                  bool changed_mode = false;

                  unparsed_string_start = pos + 1;

                  /* TODO: implement clean commando syntax parser for debug_clients, etc. */
                  if (strcmp("set tag ALL", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_ALL;
                     changed_mode = true;
                  } else if (strcmp("set tag MSG", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_MSG;
                     changed_mode = true;
                  } else if (strcmp("set tag APP", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_APP;
                     changed_mode = true;
                  } else if (strcmp("set dump OFF", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_dump_flag = false;
                  } else if (strcmp("set dump ON", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_dump_flag = true;
                  } else if (strcmp("set debug OFF", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 0;
                     changed_mode = true;
                  } else if (strcmp("set debug ERROR", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 1;
                     changed_mode = true;
                  } else if (strcmp("set debug WARNING", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 2;
                     changed_mode = true;
                  } else if (strcmp("set debug INFO", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 3;
                     changed_mode = true;
                  } else if (strcmp("set debug DEBUG", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 4;
                     changed_mode = true;
                  } else if (strcmp("set debug DPRINTF", (char *) connection->data_read_buffer) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 5;
                     changed_mode = true;
                  }

                  if (changed_mode) {
                     switch (connection->handler->debug_client_setup->dc_mode) {
                        case CL_DEBUG_CLIENT_MSG:
                        case CL_DEBUG_CLIENT_OFF: {
                           ocs::uti::ScopedMutex callback_func_lock("cl_com_debug_client_callback_func_mutex",
                                                                    &cl_com_debug_client_callback_func_mutex);
                           if (cl_com_debug_client_callback_func != nullptr) {
                              cl_com_debug_client_callback_func(0,
                                                                connection->handler->debug_client_setup->dc_app_log_level);
                           }
                           break;
                        }
                        case CL_DEBUG_CLIENT_ALL:
                        case CL_DEBUG_CLIENT_APP: {
                           ocs::uti::ScopedMutex callback_func_lock("cl_com_debug_client_callback_func_mutex",
                                                                    &cl_com_debug_client_callback_func_mutex);
                           if (cl_com_debug_client_callback_func != nullptr) {
                              cl_com_debug_client_callback_func(1,
                                                                connection->handler->debug_client_setup->dc_app_log_level);
                           }
                           break;
                        }
                     }
                  }
                  break; /* found complete string */
               }
            }
            if (unparsed_string_start != -1) {
               int i = 0;
               /* ok we had a complete string, now remove unused string from buffer */
               for (int pos = unparsed_string_start; pos < (int)connection->data_read_buffer_pos; pos++) {
                  connection->data_read_buffer[i++] = connection->data_read_buffer[pos];
               }
               connection->data_read_buffer_pos -= unparsed_string_start;
            } else {
               break; /* following string isn't complete */
            }
         }

         /* Touch endpoint, he is still active */
         if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
            cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(),
                                             connection->remote,
                                             connect_port,
                                             connection->auto_close_type, false);
         }
         gettimeofday(&connection->last_transfer_time, nullptr);   /* set receive time */
         connection->statistic->bytes_received = connection->statistic->bytes_received + size;
         connection->statistic->real_bytes_received = connection->statistic->real_bytes_received + size;
         return return_value;
      } else {
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;

         return_value = cl_com_read(connection, connection->data_read_buffer, connection->data_buffer_size, &size);

         connection->read_buffer_timeout_time = 0;

         if (return_value != CL_RETVAL_OK && return_value != CL_RETVAL_UNCOMPLETE_READ) {
            return return_value;
         }

         return_value = cl_com_create_message(&message);
         if (return_value != CL_RETVAL_OK) {
            return return_value;
         }

         CL_LOG_STR(CL_LOG_INFO, "received stream message from:", connection->remote->comp_host);
         message->message_state = CL_MS_READY;         /* set message state */
         message->message_mat = CL_MIH_MAT_NAK;      /* no acknoledge for stream messages */
         message->message_length = size;                    /* set message size */
         gettimeofday(&message->message_receive_time, nullptr);   /* set receive time */

         /* Touch endpoint, he is still active */
         if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
            cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(),
                                             connection->remote,
                                             connect_port,
                                             connection->auto_close_type, false);
         }

         /* set last transfer time of connection */
         memcpy(&connection->last_transfer_time, &message->message_receive_time, sizeof(struct timeval));

         // a zero length read is refused as before, when sge_malloc(0) returned nullptr
         if (size == 0) {
            cl_com_free_message(&message);
            return CL_RETVAL_MALLOC;
         }
         message->payload = ocs::ByteBuffer::copy_of(connection->data_read_buffer, size);
         return_value = cl_message_list_append_receive(connection, message, 1);
         if (return_value != CL_RETVAL_OK) {
            // not queued: the message is still ours (it leaked before CS-3262)
            cl_com_free_message(&message);
         } else {
            if (connection->handler != nullptr) {
               cl_com_handle_t *handle = connection->handler;
               /* increase counter for ready messages */
               ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
               handle->messages_ready_for_read = handle->messages_ready_for_read + 1;
               cl_app_message_queue_append(handle->received_message_queue, connection, nullptr, CL_MIH_MAT_UNDEFINED,
                                           ocs::ByteBuffer{}, 0, 0, 1);
               messages_ready_lock.unlock();

               cl_thread_trigger_thread_condition(handle->app_condition, 1);

            }
         }
         connection->statistic->bytes_received = connection->statistic->bytes_received + size;
         connection->statistic->real_bytes_received = connection->statistic->real_bytes_received + size;
         return return_value;
      }
   } else if (connection->data_flow_type == CL_CM_CT_MESSAGE) {

      /*
         lock order:
            1) handle->messages_ready_mutex
            2) handle->received_message_queue
            3) connection->received_message_list

         unlock order:
            1) connection->received_message_list
            2) handle->received_message_queue
            3) handle->messages_ready_mutex
      */

      const bool has_handler = connection->handler != nullptr;
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex",
                                                has_handler ? connection->handler->messages_ready_mutex : nullptr,
                                                has_handler);
      cl::RawListLock received_queue_lock(has_handler ? connection->handler->received_message_queue : nullptr,
                                          has_handler);
      cl::RawListLock received_list_lock(connection->received_message_list);
      if (!received_queue_lock.ok() || !received_list_lock.ok()) {
         // nothing is read; the caller closes the connection on this error
         return !received_queue_lock.ok() ? received_queue_lock.error() : received_list_lock.error();
      }

      message = nullptr;
      /* try to find actual message */
      message_list_element = cl_message_list_get_least_elem(connection->received_message_list);
      if (message_list_element != nullptr) {
         message = message_list_element->message;
         if (message->message_state == CL_MS_READY || message->message_state == CL_MS_PROTOCOL) {
            message = nullptr; /* already read, create new message */
         }
      }

      if (message == nullptr) {
         /* create a new message */
         return_value = cl_com_create_message(&message);
         if (return_value != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (connection->handler != nullptr) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            CL_LOG(CL_LOG_ERROR, "error creating new empty read message");
            return return_value;
         }
         message->message_state = CL_MS_INIT_RCV;
         return_value = cl_message_list_append_receive(connection, message, 0);
         if (return_value != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (connection->handler != nullptr) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            CL_LOG(CL_LOG_ERROR, "error appending new empty read message");
            return return_value;
         }
      } else {
         CL_LOG(CL_LOG_INFO, "continue previous read for message ...");
      }

      if (message->message_state == CL_MS_INIT_RCV) {

         CL_LOG(CL_LOG_INFO, "CL_MS_INIT_RCV");
         connection->data_read_buffer_pos = 0;
         connection->data_read_buffer_processed = 0;
         connection->read_gmsh_header->dl = 0;
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
         message->message_rcv_pointer = 0;
         message->message_state = CL_MS_RCV_GMSH;
      }

      if (message->message_state == CL_MS_RCV_GMSH) {
         CL_LOG(CL_LOG_INFO, "CL_MS_RCV_GMSH");
         size = 0;
         return_value = cl_com_read_GMSH(connection, &size);
         if (return_value != CL_RETVAL_OK) {
            /* header is not complete, try later */
            received_list_lock.unlock();
            if (connection->handler != nullptr) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            CL_LOG_STR(CL_LOG_INFO, "cl_com_read_GMSH returned", cl_get_error_text(return_value));

            /* recalculate timeout when some data was received */
            if (size > 0) {
               gettimeofday(&now, nullptr);
               connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
               CL_LOG(CL_LOG_INFO, "recalculate read buffer timeout time (CL_MS_RCV_GMSH)");
            } else if (connection->data_read_buffer_pos == 0) {
               /* no byte of a new message has arrived yet, e.g. the socket was readable but
                * only delivered a TLS record without application data: the connection is idle,
                * a read timeout must not close it */
               connection->read_buffer_timeout_time = 0;
            }
            return return_value;
         }
         if (connection->read_buffer_timeout_time == 0) {
            /* the read timeout was disarmed while the connection was idle, the message has
             * started now */
            gettimeofday(&now, nullptr);
            connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
         }
         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
         connection->data_read_buffer_pos = 0;
         connection->data_read_buffer_processed = 0;
         message->message_state = CL_MS_RCV_MIH;
      }

      if (message->message_state == CL_MS_RCV_MIH) {
         cl_com_MIH_t *mih_message = nullptr;
         CL_LOG(CL_LOG_INFO, "CL_MS_RCV_MIH");
         size = connection->read_gmsh_header->dl -
                (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
         if ((size + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            CL_LOG(CL_LOG_ERROR, "stream buffer to small");
            // the guards release the three locks here, the raw calls returned with all of them held
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         if (size > 0) {
            unsigned long data_read = 0;
            return_value = cl_com_read(connection, &(connection->data_read_buffer[(connection->data_read_buffer_pos)]),
                                       size, &data_read);

            connection->data_read_buffer_pos = connection->data_read_buffer_pos + data_read;
            if (return_value != CL_RETVAL_OK) {
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               CL_LOG_STR(CL_LOG_INFO, "cl_com_read returned:", cl_get_error_text(return_value));

               /* recalculate timeout when some data was received */
               if (data_read > 0) {
                  gettimeofday(&now, nullptr);
                  connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
                  CL_LOG(CL_LOG_INFO, "recalculate read buffer timeout time (CL_MS_RCV_MIH)");
               }
               return return_value;
            }
         }
         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
         return_value = cl_xml_parse_MIH(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                                         connection->read_gmsh_header->dl, &mih_message);

         if (return_value != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (connection->handler != nullptr) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            CL_LOG_STR(CL_LOG_INFO, "cl_xml_parse_MIH returned", cl_get_error_text(return_value));
            return return_value;
         }

         /* TODO: check version */
         message->message_id = mih_message->mid;
         message->message_length = mih_message->dl;
         message->message_df = mih_message->df;
         message->message_mat = mih_message->mat;
         message->message_tag = mih_message->tag;
         message->message_response_id = mih_message->rid;
         cl_com_free_mih_message(&mih_message);
         // a zero length payload is refused as before, when sge_malloc(0) returned nullptr; no sender makes one
         if (message->message_length == 0) {
            received_list_lock.unlock();
            if (connection->handler != nullptr) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            return CL_RETVAL_MALLOC;
         }
         // the size the peer announced; out of memory terminates the process as sge_malloc() did
         message->payload.resize(message->message_length);
         message->message_state = CL_MS_RCV;
      }

      if (message->message_state == CL_MS_RCV) {
         CL_LOG(CL_LOG_INFO, "CL_MS_RCV");

         size = 0;
         /* is message already complete received ? */
         if (message->message_rcv_pointer < message->message_length) {
            return_value = cl_com_read(connection,
                                       reinterpret_cast<cl_byte_t *>(message->payload.data()) +
                                       message->message_rcv_pointer,
                                       message->message_length - message->message_rcv_pointer,
                                       &size);
            message->message_rcv_pointer = message->message_rcv_pointer + size;
            if (return_value != CL_RETVAL_OK) {
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               CL_LOG_STR(CL_LOG_INFO, "cl_com_read returned:", cl_get_error_text(return_value));

               /* recalculate timeout when some data was received */
               if (size > 0) {
                  gettimeofday(&now, nullptr);
                  connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
                  CL_LOG(CL_LOG_INFO, "recalculate read buffer timeout time (CL_MS_RCV)");
               }

               return return_value;
            }
         }

         CL_LOG_STR_STR_INT(CL_LOG_INFO, "received message from:", connection->remote->comp_host,
                            connection->remote->comp_name,
                            (int) connection->remote->comp_id);

         gettimeofday(&message->message_receive_time, nullptr);
         /* set last transfer time of connection */
         memcpy(&connection->last_transfer_time, &message->message_receive_time, sizeof(struct timeval));


         connection->read_buffer_timeout_time = 0;

         connection->statistic->bytes_received = connection->statistic->bytes_received + message->message_length;
         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + message->message_length;

         connection->last_received_message_id = message->message_id;

         if (connection->connection_state == CL_CONNECTED) {
            int connect_port = 0;
            /* Touch endpoint, he is still active */
            if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
               return_value = cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(),
                                                               connection->remote,
                                                               connect_port,
                                                               connection->auto_close_type,
                                                               false);
            }
         }

         switch (message->message_df) {
            case CL_MIH_DF_BIN:
               CL_LOG(CL_LOG_INFO, "received binary message");
               message->message_state = CL_MS_READY;

               cl_com_add_debug_message(connection, nullptr, message);
               /* we have a new message for the read queue */
               new_message_for_queue = true;
               break;
            case CL_MIH_DF_XML:
               CL_LOG(CL_LOG_INFO, "received XML message");
               message->message_state = CL_MS_READY;

               cl_com_add_debug_message(connection, nullptr, message);
               /* we have a new message for the read queue */
               new_message_for_queue = true;
               break;
            default:
               CL_LOG_STR(CL_LOG_INFO, "received protocol message: ", cl_com_get_mih_df_string(message->message_df));
               message->message_state = CL_MS_PROTOCOL;
               break;
         }
      }

#ifdef CL_DO_SEND_ACK_AT_COMMLIB_LAYER
      /* send a message acknowledge when message arives at commlib layer */
      if (message->message_state == CL_MS_READY) {
         /* send acknowledge for CL_MIH_MAT_ACK type (application removed message from buffer) */
         if (message->message_mat == CL_MIH_MAT_ACK) {
            cl_commlib_send_ack_message(connection, message);
         }
      }
#endif /* CL_DO_SEND_ACK_AT_COMMLIB_LAYER */

      if (message->message_state == CL_MS_PROTOCOL) {
         cl_com_AM_t *ack_message = nullptr;
         cl_com_SIM_t *sim_message = nullptr;
         cl_com_SIRM_t *sirm_message = nullptr;
         cl_com_CCM_t *ccm_message = nullptr;
         cl_com_CCRM_t *ccrm_message = nullptr;
         cl_com_message_t *sent_message = nullptr;
         cl_message_list_elem_t *message_list_elem = nullptr;
         unsigned long run_time = 0;

         switch (message->message_df) {
            case CL_MIH_DF_SIM: {
               return_value = cl_message_list_remove_receive(connection, message, 0);
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }

               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               cl_com_add_debug_message(connection, nullptr, message);

               return_value = cl_xml_parse_SIM(reinterpret_cast<unsigned char *>(message->payload.data()),
                                               message->payload.size(), &sim_message);
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               CL_LOG(CL_LOG_INFO, "received SIM message");

               if (connection->handler != nullptr) {
                  cl_com_handle_t *handle = connection->handler;
                  const char *application_info = "not available";

                  /* we force a statistic update for qping client */
                  if (connection->remote != nullptr && connection->remote->comp_name != nullptr) {
                     if (strcmp(connection->remote->comp_name, "qping") == 0) {
                        cl_commlib_calculate_statistic(handle, true, 0);
                        if (handle->statistic->application_info != nullptr) {
                           application_info = handle->statistic->application_info;
                        }
                     }
                  }

                  gettimeofday(&now, nullptr);
                  run_time = (unsigned long) now.tv_sec - handle->start_time.tv_sec;


                  cl_commlib_send_sirm_message(connection,
                                               message,
                                               (unsigned long) handle->start_time.tv_sec,
                                               run_time,
                                               handle->statistic->unread_message_count,
                                               handle->statistic->unsend_message_count,
                                               handle->statistic->nr_of_connections,
                                               handle->statistic->application_status,
                                               application_info);
               } else {
                  cl_commlib_send_sirm_message(connection, message, 0, 0, 0, 0, 0, 0, "get status info error");
               }
               cl_com_free_message(&message);
               cl_com_free_sim_message(&sim_message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_SIRM: {
               return_value = cl_message_list_remove_receive(connection, message, 0);
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               cl_com_add_debug_message(connection, nullptr, message);

               return_value = cl_xml_parse_SIRM(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                message->payload.size(), &sirm_message);
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               CL_LOG_INT(CL_LOG_INFO, "received SIRM message for sent SIM message with id:", (int) sirm_message->mid);

               /* set sirm flag for sent SIM message with ack id from sirm */
               cl::RawListLock send_list_lock(connection->send_message_list);
               if (!send_list_lock.ok()) {
                  // handled like a SIRM for an unknown message: dropped, the SIM runs into its ack timeout
                  CL_LOG_STR(CL_LOG_ERROR, "cannot lock send message list:", cl_get_error_text(send_list_lock.error()));
               }
               message_list_elem =
                  send_list_lock.ok() ? cl_message_list_get_first_elem(connection->send_message_list) : nullptr;
               sent_message = nullptr;
               while (message_list_elem != nullptr) {
                  sent_message = message_list_elem->message;
                  if (sent_message->message_state == CL_MS_PROTOCOL) {
                     if (sent_message->message_id == sirm_message->mid) {
                        break;
                     }
                  }
                  message_list_elem = cl_message_list_get_next_elem(message_list_elem);
               }
               if (sent_message == nullptr) {
                  CL_LOG_INT(CL_LOG_ERROR, "got SIRM message for unexpected message id", (int) sirm_message->mid);
                  cl_com_free_sirm_message(&sirm_message);
               } else {
                  CL_LOG_INT(CL_LOG_INFO, "got SIRM message for SIM message id", (int) sirm_message->mid);
                  sent_message->message_sirm = sirm_message;
               }
               send_list_lock.unlock();

               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_AM: {
               return_value = cl_message_list_remove_receive(connection, message, 0);
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               cl_com_add_debug_message(connection, nullptr, message);

               return_value = cl_xml_parse_AM(reinterpret_cast<unsigned char *>(message->payload.data()),
                                              message->payload.size(), &ack_message);
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               CL_LOG_INT(CL_LOG_INFO, "received ACK message. Id of ACK message:", (int) message->message_id);

               /* set ack flag for sent message with ack id from send_message_list */
               cl::RawListLock send_list_lock(connection->send_message_list);
               if (!send_list_lock.ok()) {
                  // handled like an ACK for an unknown message: the sent message runs into its ack timeout
                  CL_LOG_STR(CL_LOG_ERROR, "cannot lock send message list:", cl_get_error_text(send_list_lock.error()));
               }
               message_list_elem =
                  send_list_lock.ok() ? cl_message_list_get_first_elem(connection->send_message_list) : nullptr;
               sent_message = nullptr;
               while (message_list_elem != nullptr) {
                  sent_message = message_list_elem->message;
                  if (sent_message->message_state == CL_MS_PROTOCOL) {
                     if (sent_message->message_id == ack_message->mid) {
                        break;
                     }
                  }
                  message_list_elem = cl_message_list_get_next_elem(message_list_elem);
               }
               if (sent_message == nullptr) {
                  CL_LOG_INT(CL_LOG_ERROR, "got ACK message for unexpected message id", (int) ack_message->mid);
               } else {
                  CL_LOG_INT(CL_LOG_INFO, "got ACK message for message id", (int) ack_message->mid);
                  sent_message->message_ack_flag = 1;
               }
               send_list_lock.unlock();


               cl_com_free_message(&message);
               cl_com_free_am_message(&ack_message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_CCM: {
               return_value = cl_message_list_remove_receive(connection, message, 0);
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               cl_com_add_debug_message(connection, nullptr, message);

               return_value = cl_xml_parse_CCM(reinterpret_cast<unsigned char *>(message->payload.data()),
                                               message->payload.size(), &ccm_message);
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_WORK) {
                     /* we have to notice this CCM ... */
                     CL_LOG(CL_LOG_INFO, "client wants to disconnect ...");
                     connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                  } else if (connection->connection_sub_state == CL_COM_SENDING_CCM) {
                     /* We already started to send a CCM ... */
                     if (connection->was_accepted) {
                        CL_LOG(CL_LOG_INFO, "ignoring CCM from client, already sending a CCM to the client");
                     } else {
                        CL_LOG(CL_LOG_INFO,
                               "already sending a CCM to client, setting sub state to CL_COM_RECEIVED_CCM, client wants also to disconnect ...");
                        connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                     }
                  } else if (connection->connection_sub_state == CL_COM_WAIT_FOR_CCRM) {
                     /* We already SENT a CCM ... */
                     if (connection->was_accepted) {
                        CL_LOG(CL_LOG_INFO, "ignoring CCM from client, already sent a CCM to the client");
                     } else {
                        CL_LOG(CL_LOG_INFO,
                               "already sent a CCM to client, resetting sub state to CL_COM_RECEIVED_CCM, client wants also to disconnect ...");
                        connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                     }
                  } else {
                     CL_LOG_STR(CL_LOG_ERROR,
                                "Protocol Error: Received connection close message (CCM), but connection is not in expected sub state:",
                                cl_com_get_connection_sub_state(connection));
                  }
               } else {
                  CL_LOG_STR(CL_LOG_ERROR,
                             "Protocol Error: Received connection close message (CCM), but connection is not in expected state:",
                             cl_com_get_connection_state(connection));
               }
               cl_com_free_message(&message);
               cl_com_free_ccm_message(&ccm_message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_CCRM: {
               return_value = cl_message_list_remove_receive(connection, message, 0);
               received_list_lock.unlock();
               if (connection->handler != nullptr) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }

               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               cl_com_add_debug_message(connection, nullptr, message);

               return_value = cl_xml_parse_CCRM(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                message->payload.size(), &ccrm_message);
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_WAIT_FOR_CCRM) {
                     connection->connection_sub_state = CL_COM_DONE;  /* CLOSE message */
                     connection->data_write_flag = CL_COM_DATA_NOT_READY;
                  } else {
                     CL_LOG_STR(CL_LOG_ERROR,
                                "Protocol Error: Received unexpected connection close response message (CCRM). Connection sub state:",
                                cl_com_get_connection_sub_state(connection));
                  }
               } else {
                  CL_LOG_STR(CL_LOG_ERROR,
                             "Protocol Error: Received unexpected connection close response message (CCRM) in connection state:",
                             cl_com_get_connection_state(connection));
               }

               cl_com_free_message(&message);
               cl_com_free_ccrm_message(&ccrm_message);
               return CL_RETVAL_OK;
            }
            default: {
               CL_LOG(CL_LOG_ERROR, "received unsupported protocol message");
               return_value = cl_message_list_remove_receive(connection, message, 0);
               if (return_value == CL_RETVAL_OK) {
                  cl_com_free_message(&message);
               }
               cl_com_add_debug_message(connection, nullptr, message);

               break;
            }
         }
      }

      if (new_message_for_queue) {
         if (connection->handler != nullptr) {
            /* increase counter for ready messages */
            connection->handler->messages_ready_for_read = connection->handler->messages_ready_for_read + 1;
            cl_app_message_queue_append(connection->handler->received_message_queue, connection, nullptr,
                                        CL_MIH_MAT_UNDEFINED, ocs::ByteBuffer{}, 0, 0, 0);

            cl_thread_trigger_thread_condition(connection->handler->app_condition, 1);
         }
      }

      received_list_lock.unlock();

      if (connection->handler != nullptr) {
         received_queue_lock.unlock();
         messages_ready_lock.unlock();
      }

   }
   return return_value;
}

/**
 * @brief Remove the messages of the send message list whose acknowledge timeout is reached
 *
 * Applies to messages in protocol state (e.g. ACK messages and SIM messages). The send message list is locked by
 * a scoped guard while it is walked.
 *
 * @param connection the connection
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a connection, the lock error if the send message list cannot be
 *         locked
 */
static int cl_commlib_handle_connection_ack_timeouts(cl_com_connection_t *connection) {
   cl_com_message_t *message = nullptr;
   cl_message_list_elem_t *message_list_elem = nullptr;
   cl_message_list_elem_t *next_message_list_elem = nullptr;

   int return_value = CL_RETVAL_OK;
   struct timeval now;
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }


   /* stream connections have no ack messages */
   if (connection->data_flow_type == CL_CM_CT_STREAM) {
      return CL_RETVAL_OK;
   }

   if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
      long timeout_time = 0;
      bool ignore_timeouts = false;

      /*
       * This code will send a sim message to the connection in order to test the connection
       * availability(Part 1/2).
       */
      if (connection->check_endpoint_flag && connection->check_endpoint_mid == 0) {
         if (connection->connection_state == CL_CONNECTED &&
             connection->connection_sub_state != CL_COM_DONE) {
            cl_commlib_send_sim_message(connection, &(connection->check_endpoint_mid));
            CL_LOG_STR_STR_INT(CL_LOG_WARNING,
                               "check connection availability by sending sim to connection:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
         }
      }

#ifdef CL_DO_COMMLIB_DEBUG
      CL_LOG(CL_LOG_INFO,"checking timeouts for ack messages");
#endif
      /* lock received messages list */
      cl::RawListLock send_list_lock(connection->send_message_list);
      if (!send_list_lock.ok()) {
         // the timeouts are checked again in the next round
         return send_list_lock.error();
      }

      /* get current timeout time */
      gettimeofday(&now, nullptr);
      ignore_timeouts = cl_com_get_ignore_timeouts_flag();

      message_list_elem = cl_message_list_get_first_elem(connection->send_message_list);
      while (message_list_elem != nullptr) {
         message = message_list_elem->message;
         next_message_list_elem = cl_message_list_get_next_elem(message_list_elem);
         if (message->message_state == CL_MS_PROTOCOL) {

            /*
             * Check out for SIRM's sent to connections when check_endpoint_flag was TRUE
             * This is Part 2/2 for connection alive tests.
             */
            if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
               if (message->message_sirm != nullptr) {
                  CL_LOG(CL_LOG_INFO, "got sirm from checked connection");
                  cl_message_list_remove_send(connection, message, 0);
                  CL_LOG_INT(CL_LOG_INFO, "endpoint runtime:", (int) message->message_sirm->runtime);
                  if (message->message_sirm->info != nullptr) {
                     CL_LOG_STR(CL_LOG_INFO, "endpoint info:   ", message->message_sirm->info);
                  }
                  cl_com_free_message(&message);
                  connection->check_endpoint_mid = 0;
                  connection->check_endpoint_flag = false; /* now the next check can be done */
                  message_list_elem = next_message_list_elem;
                  continue;
               }
            }
            timeout_time = (message->message_send_time).tv_sec + connection->handler->acknowledge_timeout;
            if (timeout_time <= now.tv_sec) {
               CL_LOG_INT(CL_LOG_ERROR, "ack timeout for message", (int) message->message_id);
               if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
                  connection->check_endpoint_mid = 0;
                  connection->check_endpoint_flag = false; /* now the next check can be done */
               }
               cl_message_list_remove_send(connection, message, 0);
               cl_com_free_message(&message);
            } else if (ignore_timeouts) {
               if (connection->connection_state == CL_CONNECTED &&
                   connection->connection_sub_state == CL_COM_WORK) {
                  CL_LOG(CL_LOG_INFO,
                         "ignore ack timeout flag is set, but this connection is connected and waiting for ack - continue waiting");
               } else {
                  CL_LOG(CL_LOG_INFO,
                         "ignore ack timeout flag is set and connection is not connected - ignore timeout");
                  if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
                     connection->check_endpoint_mid = 0;
                     connection->check_endpoint_flag = false; /* now the next check can be done */
                  }
                  cl_message_list_remove_send(connection, message, 0);
                  cl_com_free_message(&message);
               }
            }
         }
         message_list_elem = next_message_list_elem;
      }
      /* unlock received messages list */
      send_list_lock.unlock();
   }
   return return_value;
}

/**
 * @brief Find a connection to close when the handle reached its maximum number of connections
 *
 * Depending on the close mode of the handle the oldest auto-close message connection is asked to close. The
 * connection list is locked by a scoped guard during the check.
 *
 * @param handle the handle
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a handle, the lock error if the connection list cannot be locked
 */
static int cl_commlib_check_connection_count(cl_com_handle_t *handle) {
   cl_connection_list_elem_t *elem = nullptr;

   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* check max open connections */
   if (handle->max_con_close_mode != CL_ON_MAX_COUNT_OFF) {

      /* first lock the connection list */
      cl::RawListLock connection_list_lock(handle->connection_list);
      if (!connection_list_lock.ok()) {
         // the count is checked again in the next round
         return connection_list_lock.error();
      }

      /* check if we exceed the max. connection count */
      if (cl_raw_list_get_elem_count(handle->connection_list) >= handle->max_open_connections) {

         /* we have reached max connection count, set flag */
         if (!handle->max_connection_count_reached) {
            handle->max_connection_count_reached = true;
            CL_LOG(CL_LOG_ERROR, "max open connection count reached");
         }

         /* still haven't found a connection to close */
         if (!handle->max_connection_count_found_connection_to_close) {
            cl_com_connection_t *oldest_connection = nullptr;

            if (handle->max_con_close_mode == CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS) {
               /* try to find the oldest connected connection of type CL_CM_CT_MESSAGE */
               elem = cl_connection_list_get_first_elem(handle->connection_list);
               while (elem) {
                  if (elem->connection->data_flow_type == CL_CM_CT_MESSAGE &&
                      elem->connection->connection_state == CL_CONNECTED &&
                      elem->connection->connection_sub_state == CL_COM_WORK &&
                      elem->connection->auto_close_type == CL_CM_AC_ENABLED &&
                      elem->connection != handle->last_receive_message_connection) {

                     /* we haven't selected an elem till now, take the first one */
                     if (oldest_connection == nullptr) {
                        oldest_connection = elem->connection;
                     } else {
                        /* check if the actual elem is older than oldest_connection */
                        if (elem->connection->last_transfer_time.tv_sec <
                            oldest_connection->last_transfer_time.tv_sec) {
                           oldest_connection = elem->connection;
                        } else {
                           if (elem->connection->last_transfer_time.tv_sec ==
                               oldest_connection->last_transfer_time.tv_sec) {
                              if (elem->connection->last_transfer_time.tv_usec <
                                  oldest_connection->last_transfer_time.tv_usec) {
                                 oldest_connection = elem->connection;
                              }
                           }
                        }
                     }
                  }
                  elem = cl_connection_list_get_next_elem(elem);
               }
            }

            /* close connection ( if found ) */
            if (oldest_connection != nullptr) {
               cl_commlib_send_ccm_message(oldest_connection);
               oldest_connection->connection_sub_state = CL_COM_SENDING_CCM;
               handle->max_connection_count_found_connection_to_close = true;
               CL_LOG_STR(CL_LOG_WARNING, "closing connection to host:", oldest_connection->remote->comp_host);
               CL_LOG_STR(CL_LOG_WARNING, "component name:            ", oldest_connection->remote->comp_name);
               CL_LOG_INT(CL_LOG_WARNING, "component id:              ", (int) oldest_connection->remote->comp_id);
            } else {
               CL_LOG(CL_LOG_WARNING, "can't close any connection");
               handle->max_connection_count_found_connection_to_close = false;
            }
         }

         /* we have found a connection to close, check if closing is still in progress */
         if (handle->max_connection_count_found_connection_to_close) {
            int is_still_in_list = 0;
            elem = cl_connection_list_get_first_elem(handle->connection_list);
            while (elem) {
               if (elem->connection->data_flow_type == CL_CM_CT_MESSAGE &&
                   elem->connection->connection_state == CL_CONNECTED &&
                   elem->connection->connection_sub_state != CL_COM_WORK) {
                  CL_LOG_STR(CL_LOG_WARNING, "processing close of connection to host:",
                             elem->connection->remote->comp_host);
                  CL_LOG_STR(CL_LOG_WARNING, "component name:            ", elem->connection->remote->comp_name);
                  CL_LOG_INT(CL_LOG_WARNING, "component id:              ", (int) elem->connection->remote->comp_id);
                  is_still_in_list = 1;
                  break;
               }
               elem = cl_connection_list_get_next_elem(elem);
            }
            if (is_still_in_list == 0) {
               handle->max_connection_count_found_connection_to_close = false;
            } else {
               CL_LOG(CL_LOG_WARNING, "still waiting for closing of connection");
            }
         }
      } else {
         /* we have enough free connections, check if connection count reached flag is set */
         if (handle->max_connection_count_reached) {
            handle->max_connection_count_reached = false;
            handle->max_connection_count_found_connection_to_close = false;
            CL_LOG(CL_LOG_ERROR, "new connections enabled again");
         }
      }
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Send the queued debug messages to the connected debug clients (`qping -dump`)
 *
 * The connection list is locked by a scoped guard if @p lock_list is set; the debug message list and the send
 * message lists are held by guards only around the regions that use them. Without a connected debug client the
 * debug message creation is turned off.
 *
 * @param handle the handle
 * @param lock_list whether to lock the connection list; false if the caller holds its lock
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS, CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED, CL_RETVAL_UNKNOWN, or the lock error
 *         if the connection list or the debug message list cannot be locked
 */
static int cl_commlib_handle_debug_clients(cl_com_handle_t *handle, bool lock_list) {

   cl_connection_list_elem_t *elem = nullptr;
   cl_string_list_elem_t *string_elem = nullptr;
   char *log_string = nullptr;
   bool list_empty = false;
   bool flushed_client = false;
   bool had_data_to_flush = false;


   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no handle specified");
      return CL_RETVAL_PARAMS;
   }

   if (handle->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_OFF) {
      CL_LOG(CL_LOG_INFO, "debug clients not enabled");
      return CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED;
   }

   if (handle->debug_client_setup->dc_debug_list == nullptr) {
      CL_LOG(CL_LOG_INFO, "debug clients not supported");
      return CL_RETVAL_UNKNOWN;
   }

   cl::RawListLock connection_list_lock(handle->connection_list, lock_list);
   if (!connection_list_lock.ok()) {
      return connection_list_lock.error();
   }

   cl::RawListLock debug_list_lock(handle->debug_client_setup->dc_debug_list);
   if (!debug_list_lock.ok()) {
      return debug_list_lock.error();
   }
   CL_LOG_INT(CL_LOG_INFO, "elements to flush:",
              (int) cl_raw_list_get_elem_count(handle->debug_client_setup->dc_debug_list));
   debug_list_lock.unlock();

   while (!list_empty) {
      log_string = nullptr;
      if (debug_list_lock.lock() != CL_RETVAL_OK) {
         // the rest of the debug messages is flushed in a later round
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock debug message list:", cl_get_error_text(debug_list_lock.error()));
         break;
      }
      string_elem = cl_string_list_get_first_elem(handle->debug_client_setup->dc_debug_list);
      if (string_elem != nullptr) {
         cl_raw_list_remove_elem(handle->debug_client_setup->dc_debug_list, string_elem->raw_elem);
         log_string = string_elem->string;
         had_data_to_flush = true;
         sge_free(&string_elem);
      } else {
         list_empty = true;
      }
      debug_list_lock.unlock();

      if (log_string != nullptr) {
         elem = cl_connection_list_get_first_elem(handle->connection_list);
         while (elem) {
            cl_com_connection_t *connection = elem->connection;
            if (connection->data_flow_type == CL_CM_CT_STREAM && connection->connection_state == CL_CONNECTED) {
               if (strcmp(connection->remote->comp_name, CL_COM_DEBUG_CLIENT_NAME) == 0) {
                  cl_com_message_t *message = nullptr;

                  /* flush debug client */
                  CL_LOG_STR_STR_INT(CL_LOG_INFO, "flushing debug client:",
                                     connection->remote->comp_host,
                                     connection->remote->comp_name,
                                     (int) connection->remote->comp_id);

                  cl::RawListLock send_list_lock(connection->send_message_list);
                  if (!send_list_lock.ok()) {
                     // this debug client misses the message, but it is still connected: the debug mode stays on
                     CL_LOG_STR(CL_LOG_ERROR, "cannot lock send message list:",
                                cl_get_error_text(send_list_lock.error()));
                     flushed_client = true;
                     elem = cl_connection_list_get_next_elem(elem);
                     continue;
                  }

                  if (cl_com_setup_message(&message, connection,
                                           ocs::ByteBuffer::copy_of(log_string, strlen(log_string)),
                                           CL_MIH_MAT_NAK, 0, 0) == CL_RETVAL_OK &&
                      cl_message_list_append_send(connection, message, 0) != CL_RETVAL_OK) {
                     // not queued: the message is still ours (it leaked before CS-3262)
                     cl_com_free_message(&message);
                  }
                  send_list_lock.unlock();
                  flushed_client = true;
               }
            }
            elem = cl_connection_list_get_next_elem(elem);
         }
         sge_free(&log_string);
         log_string = nullptr;
      }
   }

   if (had_data_to_flush && !flushed_client) {
      /* no connected debug clients, turn off debug message flushing */
      CL_LOG(CL_LOG_ERROR, "disable debug client message creation");
      handle->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_OFF;
      ocs::uti::ScopedMutex callback_func_lock("cl_com_debug_client_callback_func_mutex",
                                               &cl_com_debug_client_callback_func_mutex);
      if (cl_com_debug_client_callback_func != nullptr) {
         cl_com_debug_client_callback_func(0, handle->debug_client_setup->dc_app_log_level);
      }
   }

   if (lock_list) {
      connection_list_lock.unlock();
   }

   if (flushed_client) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            CL_LOG(CL_LOG_INFO, "no threads enabled");
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            /* we just want to trigger write , no wait for read*/
            CL_LOG(CL_LOG_INFO, "trigger write thread");
            cl_thread_trigger_event(handle->write_thread);
            break;
      }
   }
   return CL_RETVAL_OK;
}

/** @brief The handle's current counters
 * @param handle the handle
 * @param statistics receives them
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_actual_statistic_data(cl_com_handle_t *handle, cl_com_handle_statistic_t **statistics) {
   int ret_val = CL_RETVAL_OK;
   if (handle == nullptr || statistics == nullptr || *statistics != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *statistics = (cl_com_handle_statistic_t *) sge_malloc(sizeof(cl_com_handle_statistic_t));
   if (*statistics == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      sge_free(statistics);
      return connection_list_lock.error();
   }
   if ((ret_val = cl_commlib_calculate_statistic(handle, true, 0)) == CL_RETVAL_OK) {
      memcpy(*statistics, handle->statistic, sizeof(cl_com_handle_statistic_t));
      (*statistics)->application_info = nullptr;
      if (handle->statistic->application_info != nullptr) {
         (*statistics)->application_info = strdup(handle->statistic->application_info);
      } else {
         (*statistics)->application_info = strdup("not available");
      }
   }
   connection_list_lock.unlock();

   if (ret_val != CL_RETVAL_OK) {
      // nothing was copied, application_info is not set
      sge_free(statistics);
      return ret_val;
   }
   if ((*statistics)->application_info == nullptr) {
      cl_com_free_handle_statistic(statistics);
      return CL_RETVAL_MALLOC;
   }

   return ret_val;
}

/**
 * @brief Remove an external file descriptor from the file descriptor list of a handle
 *
 * @param handle the handle
 * @param fd the descriptor
 * @param lock non zero to lock the list (by a scoped guard); 0 if the caller holds its lock
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS if the descriptor is not registered, the lock error if the list cannot be
 *         locked, else the error of the unregister
 */
static int cl_commlib_external_fd_unregister(cl_com_handle_t *handle, int fd, int lock) {
   int ret_val = CL_RETVAL_PARAMS;
   cl_fd_list_elem_t *elem = nullptr;

   if (handle == nullptr || !cl_com_is_valid_fd(fd) || handle->file_descriptor_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock fd_list_lock(handle->file_descriptor_list, lock != 0);
   if (!fd_list_lock.ok()) {
      return fd_list_lock.error();
   }

   elem = cl_fd_list_get_first_elem(handle->file_descriptor_list);

   while (elem) {
      if (elem->data->fd == fd) {
         /* found matching element */
         ret_val = cl_fd_list_unregister_fd(handle->file_descriptor_list, elem, 0);
         break;
      }
      elem = cl_fd_list_get_next_elem(elem);
   }
   if (lock != 0) {
      fd_list_lock.unlock();
   }

   return ret_val;
}

/** @brief Put an application descriptor into the commlib's `poll()`
 *
 * Saves the application from running a second event loop beside the
 * commlib's.
 *
 * The connection list, cl_com_external_fd_list_setup_mutex and the file descriptor list are held by scoped guards
 * one after the other; the setup mutex is released on a failed list setup too.
 *
 * @param handle the handle
 * @param fd the descriptor
 * @param callback called when it becomes ready
 * @param mode what to watch it for
 * @param user_data passed back to the callback
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_external_fd_register(cl_com_handle_t *handle,
                                int fd,
                                cl_fd_func_t callback,
                                cl_select_method_t mode,
                                void *user_data) {
   int ret_val = CL_RETVAL_OK;
   int con_fd = -1;
   cl_com_fd_data_t *new_fd = nullptr;
   cl_connection_list_elem_t *con_elem = nullptr;

   if (handle == nullptr || !cl_com_is_valid_fd(fd) || callback == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* check if the fd is already registered in the connection list */

   cl_com_connection_get_fd(handle->service_handler, &con_fd);
   if (fd == con_fd) {
      return CL_RETVAL_DUP_SOCKET_FD_ERROR;
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      return connection_list_lock.error();
   }
   con_elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (con_elem) {
      cl_com_connection_get_fd(con_elem->connection, &con_fd);
      if (fd == con_fd) {
         return CL_RETVAL_DUP_SOCKET_FD_ERROR;
      }
      con_elem = cl_connection_list_get_next_elem(con_elem);
   }
   connection_list_lock.unlock();

   ocs::uti::ScopedMutex fd_list_setup_lock("cl_com_external_fd_list_setup_mutex",
                                            &cl_com_external_fd_list_setup_mutex);
   if (handle->file_descriptor_list == nullptr) {
      if ((ret_val = cl_fd_list_setup(&(handle->file_descriptor_list), "external file descriptor list")) !=
          CL_RETVAL_OK) {
         return ret_val;
      }
   }
   fd_list_setup_lock.unlock();

   new_fd = (cl_com_fd_data_t *) sge_malloc(sizeof(cl_com_fd_data_t));
   if (new_fd == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   new_fd->fd = fd;
   new_fd->callback = callback;
   new_fd->select_mode = mode;
   new_fd->user_data = user_data;
   new_fd->read_ready = false;
   new_fd->write_ready = false;
   new_fd->ready_for_writing = false;


   /* if the fd already extists, delete it */

   cl::RawListLock fd_list_lock(handle->file_descriptor_list);
   if (!fd_list_lock.ok()) {
      sge_free(&new_fd);
      return fd_list_lock.error();
   }
   if (cl_commlib_external_fd_unregister(handle, fd, 0) == CL_RETVAL_OK) {
      CL_LOG(CL_LOG_WARNING, "fd was already registered, will be overwritten with the new one");
   }

   ret_val = cl_fd_list_register_fd(handle->file_descriptor_list, new_fd, 0);

   return ret_val;
}

/** @brief Take an application descriptor back out
 * @param handle the handle
 * @param fd the descriptor
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_external_fd_unregister(cl_com_handle_t *handle, int fd) {
   return cl_commlib_external_fd_unregister(handle, fd, 1);
}

/** @brief Tell the commlib the application has something to write on a descriptor
 * @param handle the handle
 * @param fd the descriptor
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_external_fd_set_write_ready(cl_com_handle_t *handle, int fd) {
   int ret_val = CL_RETVAL_PARAMS;
   cl_fd_list_elem_t *elem = nullptr;

   if (handle == nullptr || !cl_com_is_valid_fd(fd) || handle->file_descriptor_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock fd_list_lock(handle->file_descriptor_list);
   if (!fd_list_lock.ok()) {
      return fd_list_lock.error();
   }
   elem = cl_fd_list_get_first_elem(handle->file_descriptor_list);

   while (elem) {
      if (elem->data->fd == fd) {
         elem->data->ready_for_writing = true;
         cl_thread_trigger_event(handle->write_thread);
         ret_val = CL_RETVAL_OK;
         break;
      }
      elem = cl_fd_list_get_next_elem(elem);
   }

   return ret_val;
}

/** @brief Register the hook told when a debug client attaches or detaches
 * @param debug_client_callback_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_application_debug_client_callback_func(cl_app_debug_client_func_t debug_client_callback_func) {
   ocs::uti::ScopedMutex callback_func_lock("cl_com_debug_client_callback_func_mutex",
                                            &cl_com_debug_client_callback_func_mutex);
   cl_com_debug_client_callback_func = *debug_client_callback_func;
   return CL_RETVAL_OK;
}

static void cl_com_default_application_debug_client_callback(int dc_connected, int debug_level) {
   if (dc_connected == 1) {
      CL_LOG(CL_LOG_INFO, "a application debug client is connected");
   } else {
      CL_LOG(CL_LOG_INFO, "no application debug client connected");
   }

   CL_LOG_INT(CL_LOG_INFO, "debug level is:", debug_level);
}

/** @def CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING
 * @brief Line format of an application message in the debug client stream
 *
 * Tag, timestamp and text, tab separated - `qping -dump` parses this.
 *
 * @note Defined inside the body of #cl_com_application_debug, which is why it
 *       is documented here at file scope: doxygen lists it as a file macro but
 *       takes no comment placed next to it.
 */

/** @brief Send a line of the application's own to attached debug clients
 * @param handle the handle
 * @param message the line
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_application_debug(cl_com_handle_t *handle, const char *message) {
#define CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING "%lu\t%.6f\t%s\n"
   int ret_val = CL_RETVAL_OK;
   double time_now = 0.0;
   char *dm_buffer = nullptr;
   unsigned long dm_buffer_len = 0;
   cl_com_debug_message_tag_t debug_message_tag = CL_DMT_APP_MESSAGE;
   struct timeval now;

   if (handle == nullptr || message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* don't add default case for this switch! */
   switch (handle->debug_client_setup->dc_mode) {
      case CL_DEBUG_CLIENT_OFF:
      case CL_DEBUG_CLIENT_MSG:
         return CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED;
      case CL_DEBUG_CLIENT_APP:
      case CL_DEBUG_CLIENT_ALL:
         break;
   }

   gettimeofday(&now, nullptr);
   time_now = now.tv_sec + (now.tv_usec / 1000000.0);

   dm_buffer_len += cl_util_get_ulong_number_length((unsigned long) debug_message_tag);
   dm_buffer_len += cl_util_get_double_number_length(time_now);
   dm_buffer_len += strlen(message);
   dm_buffer_len += strlen(CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING);
   dm_buffer_len += 1;

   dm_buffer = sge_malloc(sizeof(char) * dm_buffer_len);
   if (dm_buffer == nullptr) {
      return CL_RETVAL_MALLOC;
   } else {
      unsigned long i;
      int found_last = 0;
      snprintf(dm_buffer, dm_buffer_len, CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING,
               (unsigned long) debug_message_tag,
               time_now,
               message);

      /*
       * remove all "\n" execpt the last one, because any additional "\n" in application message
       * would break qping message format parsing.
       */
      for (i = dm_buffer_len - 1; i > 0; i--) {
         if (dm_buffer[i] == '\n') {
            if (found_last == 1) {
               dm_buffer[i] = ' ';
            }
            found_last = 1;
         }
      }
      ret_val = cl_string_list_append_string(handle->debug_client_setup->dc_debug_list, dm_buffer, 1);
      sge_free(&dm_buffer);
   }

   return ret_val;
}

#if defined(OCS_WITH_OPENSSL)
/** @brief Renew the server context if its certificate changed on disk
 *
 * Lets a long running service pick up a replaced certificate without a
 * restart.
 *
 * The connection list of the handle is locked by a scoped guard while the context is checked and replaced.
 *
 * @param handle the handle
 * @param was_renewed set true when the context was rebuilt
 * @param error_dstr receives the reason when it could not be
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_check_refresh_server_context(cl_com_handle_t *handle, bool &was_renewed, dstring *error_dstr) {
   DENTER(TOP_LAYER);
   int ret_val = CL_RETVAL_OK;
   was_renewed = false;

   // We lock the connection list.
   // This should ensure that the openssl context will not be accessed (when creating new connections).
   cl::RawListLock connection_list_lock(handle != nullptr ? handle->connection_list : nullptr, handle != nullptr);
   if (!connection_list_lock.ok()) {
      sge_dstring_sprintf(error_dstr, "cl_commlib_check_refresh_server_context: cannot lock connection list: %s",
                          cl_get_error_text(connection_list_lock.error()));
      DRETURN(connection_list_lock.error());
   }

   if (handle != nullptr && handle->ssl_server_context != nullptr) {
      if (handle->ssl_server_context->certificate_recreate_required()) {
         DPRINTF("===> context needs to be recreated\n");
         // Create a copy of the context with a new certificate
         ocs::uti::OpenSSL::OpenSSLContext *new_ssl_server_context = ocs::uti::OpenSSL::OpenSSLContext::create(handle->ssl_server_context, error_dstr, true);
         if (new_ssl_server_context != nullptr) {
            // Make sure that the context will be deleted once the last connection using it has been closed.
            DPRINTF("  -> got a new context, marking old one for deletion - it will still be used by open connections\n");
            ocs::uti::OpenSSL::OpenSSLContext::mark_context_for_deletion(handle->ssl_server_context);
            DPRINTF("  -> using new context in handle\n");
            handle->ssl_server_context = new_ssl_server_context;
            was_renewed = true;
         } else {
            ret_val = CL_RETVAL_SSL_CERTIFICATE_ERROR;
            CL_LOG_STR(CL_LOG_ERROR, "failed to create new OpenSSLContext for certificate refresh", sge_dstring_get_string(error_dstr));
            // we keep the old context with a certificate which will probably expire soon - try again later
         }
      }
   } else {
      if (handle == nullptr) {
         sge_dstring_sprintf(error_dstr, "cl_commlib_check_refresh_server_context: nullptr passed as commlib handle");
      } else {
         sge_dstring_sprintf(error_dstr, "cl_commlib_check_refresh_server_context: ssl_server_context is nullptr");
      }
      ret_val = CL_RETVAL_PARAMS;
   }

   // Now the handle can be used again to work on connections.
   connection_list_lock.unlock();

   DRETURN(ret_val);
}
#endif

/**
 * @brief Update the statistics of a handle, at most once a second unless forced
 *
 * The connection list is locked by a scoped guard if @p lock_list is set, cl_com_application_mutex while the
 * status function of the application is called.
 *
 * @param handle the handle
 * @param force_update update even if the last update is less than a second ago
 * @param lock_list whether to lock the connection list; false if the caller holds its lock
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a handle, the lock error if the connection list cannot be locked
 */
static int cl_commlib_calculate_statistic(cl_com_handle_t *handle, bool force_update, bool lock_list) {
   cl_connection_list_elem_t *elem = nullptr;
   struct timeval now;
   double handle_time_last = 0.0;
   double handle_time_now = 0.0;
   double handle_time_range = 0.0;
   double con_per_second = 0.0;
   double kbits_sent = 0.0;
   double kbits_received = 0.0;
   double real_kbits_sent = 0.0;
   double real_kbits_received = 0.0;
   double send_pay_load = 0.0;
   double receive_pay_load = 0.0;
   char help[256];

   cl_com_con_statistic_t *con_stat = nullptr;
   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no handle specified");
      return CL_RETVAL_PARAMS;
   }
   gettimeofday(&now, nullptr);
   /* only update every 60 seconds - execpt force_update is true */
   if (!force_update) {
      if (now.tv_sec < handle->last_statistic_update_time.tv_sec) {
         /* system clock was modified */
         handle->last_statistic_update_time.tv_sec = 0;
      }
      if (now.tv_sec - handle->last_statistic_update_time.tv_sec < 60) {
         CL_LOG(CL_LOG_DEBUG, "skipping statistic update - update time not reached");
         return CL_RETVAL_OK;
      }
   }

   cl::RawListLock connection_list_lock(handle->connection_list, lock_list);
   if (!connection_list_lock.ok()) {
      return connection_list_lock.error();
   }
   gettimeofday(&now, nullptr);  /* right after getting the lock */

   handle->last_statistic_update_time.tv_sec = now.tv_sec;
   handle->last_statistic_update_time.tv_usec = now.tv_usec;

   handle_time_now = now.tv_sec + (now.tv_usec / 1000000.0);
   handle_time_last = handle->statistic->last_update.tv_sec + (handle->statistic->last_update.tv_usec / 1000000.0);
   handle_time_range = handle_time_now - handle_time_last;

   CL_LOG(CL_LOG_INFO, "performing statistic update");
   handle->statistic->last_update.tv_sec = now.tv_sec;
   handle->statistic->last_update.tv_usec = now.tv_usec;

   /* get application status */
   ocs::uti::ScopedMutex application_mutex_lock("cl_com_application_mutex", &cl_com_application_mutex);
   handle->statistic->application_status = 99999;
   if (cl_com_application_status_func != nullptr) {
      if (handle->statistic->application_info != nullptr) {
         sge_free(&(handle->statistic->application_info));
      }
      handle->statistic->application_status = cl_com_application_status_func(&(handle->statistic->application_info));
   }
   application_mutex_lock.unlock();

   con_per_second = handle->statistic->new_connections / handle_time_range;

   handle->statistic->new_connections = 0;
   handle->statistic->unsend_message_count = 0;
   handle->statistic->unread_message_count = 0;
   handle->statistic->nr_of_connections = cl_raw_list_get_elem_count(handle->connection_list);
   elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (elem) {
      /* elem->connection */
      con_stat = elem->connection->statistic;
      if (con_stat) {
         handle->statistic->bytes_sent = handle->statistic->bytes_sent + con_stat->bytes_sent;
         handle->statistic->real_bytes_sent = handle->statistic->real_bytes_sent + con_stat->real_bytes_sent;
         handle->statistic->bytes_received = handle->statistic->bytes_received + con_stat->bytes_received;
         handle->statistic->real_bytes_received =
                 handle->statistic->real_bytes_received + con_stat->real_bytes_received;
         con_stat->bytes_sent = 0;
         con_stat->bytes_received = 0;
         con_stat->real_bytes_sent = 0;
         con_stat->real_bytes_received = 0;

         handle->statistic->unsend_message_count = handle->statistic->unsend_message_count +
                                                   cl_raw_list_get_elem_count(elem->connection->send_message_list);
         handle->statistic->unread_message_count = handle->statistic->unread_message_count +
                                                   cl_raw_list_get_elem_count(elem->connection->received_message_list);
      }
      elem = cl_connection_list_get_next_elem(elem);
   }
   if (handle_time_range > 0.0) {
      kbits_sent = ((handle->statistic->bytes_sent / 1024.0) * 8.0) / handle_time_range;
      kbits_received = ((handle->statistic->bytes_received / 1024.0) * 8.0) / handle_time_range;
      real_kbits_sent = ((handle->statistic->real_bytes_sent / 1024.0) * 8.0) / handle_time_range;
      real_kbits_received = ((handle->statistic->real_bytes_received / 1024.0) * 8.0) / handle_time_range;
   }

   if (real_kbits_sent > 0.0) {
      send_pay_load = kbits_sent / real_kbits_sent;
   }
   if (real_kbits_received > 0.0) {
      receive_pay_load = kbits_received / real_kbits_received;
   }


   snprintf(help, 256, "           %.3f", handle_time_range);
   CL_LOG_STR(CL_LOG_INFO, "time_range:", help);

   snprintf(help, 256, "  %.3f", con_per_second);
   CL_LOG_STR(CL_LOG_INFO, "new connections/sec:", help);

   snprintf(help, 256, "           %.3f", send_pay_load);
   CL_LOG_STR(CL_LOG_INFO, "sent ratio:", help);
   snprintf(help, 256, "          %.3f", kbits_sent);
   CL_LOG_STR(CL_LOG_INFO, "sent kbit/s:", help);
   snprintf(help, 256, "     %.3f", real_kbits_sent);
   CL_LOG_STR(CL_LOG_INFO, "real sent kbit/s:", help);


   snprintf(help, 256, "        %.3f", receive_pay_load);
   CL_LOG_STR(CL_LOG_INFO, "receive ratio:", help);
   snprintf(help, 256, "      %.3f", kbits_received);
   CL_LOG_STR(CL_LOG_INFO, "received kbit/s:", help);
   snprintf(help, 256, " %.3f", real_kbits_received);
   CL_LOG_STR(CL_LOG_INFO, "real received kbit/s:", help);


   snprintf(help, 256, "           %.3f", (double) handle->statistic->bytes_sent / 1024.0);
   CL_LOG_STR(CL_LOG_INFO, "sent kbyte:", help);
   snprintf(help, 256, "      %.3f", (double) handle->statistic->real_bytes_sent / 1024.0);
   CL_LOG_STR(CL_LOG_INFO, "real sent kbyte:", help);


   snprintf(help, 256, "       %.3f", (double) handle->statistic->bytes_received / 1024.0);
   CL_LOG_STR(CL_LOG_INFO, "received kbyte:", help);
   snprintf(help, 256, "  %.3f", (double) handle->statistic->real_bytes_received / 1024.0);
   CL_LOG_STR(CL_LOG_INFO, "real received kbyte:", help);


   snprintf(help, 256, " %ld", handle->statistic->unsend_message_count);
   CL_LOG_STR(CL_LOG_INFO, "unsend_message_count:", help);

   snprintf(help, 256, " %ld", handle->statistic->unread_message_count);
   CL_LOG_STR(CL_LOG_INFO, "unread_message_count:", help);

   snprintf(help, 256, "     %ld", handle->statistic->nr_of_connections);
   CL_LOG_STR(CL_LOG_INFO, "open connections:", help);

   snprintf(help, 256, "    %ld", handle->statistic->application_status);
   CL_LOG_STR(CL_LOG_INFO, "application state:", help);

   if (handle->statistic->application_info != nullptr) {
      snprintf(help, 256, "    %s", handle->statistic->application_info);
      CL_LOG_STR(CL_LOG_INFO, "application state:", help);
   }

   handle->statistic->bytes_sent = 0;
   handle->statistic->bytes_received = 0;
   handle->statistic->real_bytes_sent = 0;
   handle->statistic->real_bytes_received = 0;

   if (lock_list) {
      connection_list_lock.unlock();
   }
   return CL_RETVAL_OK;
}

static int cl_commlib_finish_request_completeness(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* reset buffer variables (used for STREAM debug_clients) */
   connection->data_write_buffer_pos = 0;
   connection->data_write_buffer_processed = 0;
   connection->data_write_buffer_to_send = 0;

   connection->data_read_buffer_processed = 0;
   connection->data_read_buffer_pos = 0;

   if (connection->was_accepted) {
      int connect_port = 0;
      if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
         if (connect_port > 0) {
            CL_LOG_STR(CL_LOG_INFO, "comp_host :", connection->remote->comp_host);
            CL_LOG_STR(CL_LOG_INFO, "comp_name :", connection->remote->comp_name);
            CL_LOG_INT(CL_LOG_INFO, "comp_id   :", (int) connection->remote->comp_id);
            CL_LOG_INT(CL_LOG_INFO, "new connected client can be reached at port", (int) connect_port);
            if (connection->auto_close_type == CL_CM_AC_ENABLED) {
               CL_LOG(CL_LOG_INFO, "new connected client supports auto close");
            }
            cl_com_append_known_endpoint(connection->remote, connect_port, connection->auto_close_type, false);

         } else {
            CL_LOG(CL_LOG_INFO, "client does not provide service port");
         }
      }
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Write the next message, or the rest of it, of the send message list of a connection
 *
 * The connection list must be locked by the caller. The send message list is locked by a scoped guard while the
 * message is written; on an incomplete write the lock is released before the write timeout is recalculated.
 *
 * @param connection the connection to write to
 * @return CL_RETVAL_OK, CL_RETVAL_SEND_ERROR if the message could not be sent completely, the lock error if the
 *         send message list cannot be locked, else the error of the write or another `CL_RETVAL_*` code
 */
static int cl_commlib_handle_connection_write(cl_com_connection_t *connection) {
   cl_com_message_t *message = nullptr;
   cl_message_list_elem_t *message_list_elem = nullptr;
   cl_message_list_elem_t *next_message_list_elem = nullptr;
   int return_value = CL_RETVAL_OK;
   struct timeval now;
   int connect_port = 0;

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (connection->data_flow_type == CL_CM_CT_STREAM) {

      cl::RawListLock send_list_lock(connection->send_message_list);
      if (!send_list_lock.ok()) {
         return send_list_lock.error();
      }

      message_list_elem = cl_message_list_get_first_elem(connection->send_message_list);
      if (message_list_elem != nullptr) {
         message = message_list_elem->message;
      } else {
         connection->data_write_flag = CL_COM_DATA_NOT_READY;
         return CL_RETVAL_OK;
      }

      if (message->message_state == CL_MS_INIT_SND) {
         message->message_snd_pointer = 0;
         message->message_state = CL_MS_SND;
         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
      }

      if (message->message_state == CL_MS_SND) {
         unsigned long written = 0;
         return_value = cl_com_write(connection,
                                     reinterpret_cast<cl_byte_t *>(message->payload.data()) +
                                     message->message_snd_pointer,
                                     message->message_length - message->message_snd_pointer,
                                     &written);
         message->message_snd_pointer = message->message_snd_pointer + written;
         if (return_value != CL_RETVAL_OK) {
            return return_value;
         }
         if (message->message_snd_pointer == message->message_length) {
            message->message_state = CL_MS_READY;
         } else {
            return CL_RETVAL_SEND_ERROR;
         }
      }

      if (message->message_state == CL_MS_READY) {
         connection->write_buffer_timeout_time = 0;
         connection->statistic->bytes_sent = connection->statistic->bytes_sent + message->message_length;
         connection->statistic->real_bytes_sent = connection->statistic->real_bytes_sent + message->message_length;
         if (cl_message_list_remove_send(connection, message, 0) == CL_RETVAL_OK) {
            cl_com_free_message(&message);
         }

         if (cl_message_list_get_first_elem(connection->send_message_list) == nullptr) {
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         } else {
            connection->data_write_flag = CL_COM_DATA_READY;
         }

         send_list_lock.unlock();

         /* set last transfer time of connection */
         gettimeofday(&connection->last_transfer_time, nullptr);

         /* Touch endpoint, he is still active */
         if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
            cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(),
                                             connection->remote,
                                             connect_port,
                                             connection->auto_close_type, false);
         }
      }
   } else if (connection->data_flow_type == CL_CM_CT_MESSAGE) {

      cl::RawListLock send_list_lock(connection->send_message_list);
      if (!send_list_lock.ok()) {
         return send_list_lock.error();
      }
      message = nullptr;
#ifdef CL_DO_COMMLIB_DEBUG
      CL_LOG_INT(CL_LOG_INFO,"number of messages in send list:",(int)cl_raw_list_get_elem_count(connection->send_message_list));
#endif

      message = nullptr;
      message_list_elem = cl_message_list_get_first_elem(connection->send_message_list);
      while (message_list_elem != nullptr) {
         if (message_list_elem->message->message_state == CL_MS_PROTOCOL ||
             message_list_elem->message->message_state == CL_MS_READY) {
            message_list_elem = cl_message_list_get_next_elem(message_list_elem);
            continue;
         }
         message = message_list_elem->message;
         break;
      }

      if (message == nullptr) {
         connection->data_write_flag = CL_COM_DATA_NOT_READY;
         return CL_RETVAL_OK;
      }

      next_message_list_elem = cl_message_list_get_next_elem(message_list_elem);

      if (message->message_state == CL_MS_INIT_SND) {
         unsigned long gmsh_message_size = 0;
         unsigned long mih_message_size = 0;

         mih_message_size = CL_MIH_MESSAGE_SIZE;
         mih_message_size += cl_util_get_ulong_number_length(message->message_id);
         mih_message_size += cl_util_get_ulong_number_length(message->message_length);
         mih_message_size += strlen(cl_com_get_mih_df_string(message->message_df));
         mih_message_size += strlen(cl_com_get_mih_mat_string(message->message_mat));
         mih_message_size += cl_util_get_ulong_number_length(message->message_tag);
         mih_message_size += cl_util_get_ulong_number_length(message->message_response_id);

         if (connection->data_buffer_size < (mih_message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(mih_message_size);
         if (connection->data_buffer_size < (gmsh_message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         snprintf((char *) connection->data_write_buffer, connection->data_buffer_size, CL_GMSH_MESSAGE,
                  mih_message_size);

         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = gmsh_message_size;
         message->message_snd_pointer = 0;
         message->message_state = CL_MS_SND_GMSH;
      }

      if (message->message_state == CL_MS_SND_GMSH) {
         unsigned long written = 0;
         return_value = cl_com_write(connection,
                                     &(connection->data_write_buffer[connection->data_write_buffer_pos]),
                                     connection->data_write_buffer_to_send,
                                     &written);
         connection->data_write_buffer_pos = connection->data_write_buffer_pos + written;
         connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - written;
         if (return_value != CL_RETVAL_OK) {
            send_list_lock.unlock();

            /* recalculate timeout when some data was written */
            if (written > 0) {
               gettimeofday(&now, nullptr);
               connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
               CL_LOG(CL_LOG_INFO, "recalculate write buffer timeout time (CL_MS_SND_GMSH)");
            }
            return return_value;
         }
         if (connection->data_write_buffer_to_send > 0) {
            return CL_RETVAL_SEND_ERROR;
         }
         connection->statistic->real_bytes_sent =
                 connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;

         snprintf((char *) connection->data_write_buffer,
                  connection->data_buffer_size,
                  CL_MIH_MESSAGE,
                  CL_MIH_MESSAGE_VERSION,
                  message->message_id,
                  message->message_length,
                  cl_com_get_mih_df_string(message->message_df),
                  cl_com_get_mih_mat_string(message->message_mat),
                  message->message_tag,
                  message->message_response_id);

#ifdef CL_DO_COMMLIB_DEBUG
                                                                                                                                 CL_LOG_STR(CL_LOG_DEBUG,"write buffer:",(char*)connection->data_write_buffer);
          CL_LOG_STR(CL_LOG_INFO,"CL_MS_SND_GMSH, MIH: ",(char*)connection->data_write_buffer );
#endif

         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = strlen((char *) connection->data_write_buffer);

         message->message_snd_pointer = 0;
         message->message_state = CL_MS_SND_MIH;
      }

      if (message->message_state == CL_MS_SND_MIH) {
         unsigned long written = 0;
         return_value = cl_com_write(connection,
                                     &(connection->data_write_buffer[connection->data_write_buffer_pos]),
                                     connection->data_write_buffer_to_send,
                                     &written);
         connection->data_write_buffer_pos = connection->data_write_buffer_pos + written;
         connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - written;
         if (return_value != CL_RETVAL_OK) {
            send_list_lock.unlock();

            /* recalculate timeout when some data was written */
            if (written > 0) {
               gettimeofday(&now, nullptr);
               connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
               CL_LOG(CL_LOG_INFO, "recalculate write buffer timeout time (CL_MS_SND_MIH)");
            }
            return return_value;
         }
         if (connection->data_write_buffer_to_send > 0) {
            return CL_RETVAL_SEND_ERROR;
         }
         connection->statistic->real_bytes_sent =
                 connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;

         message->message_state = CL_MS_SND;
      }

      if (message->message_state == CL_MS_SND) {
         unsigned long written = 0;
         return_value = cl_com_write(connection,
                                     reinterpret_cast<cl_byte_t *>(message->payload.data()) +
                                     message->message_snd_pointer,
                                     message->message_length - message->message_snd_pointer,
                                     &written);
         message->message_snd_pointer = message->message_snd_pointer + written;
         if (return_value != CL_RETVAL_OK) {
            send_list_lock.unlock();

            /* recalculate timeout when some data was written */
            if (written > 0) {
               gettimeofday(&now, nullptr);
               connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
               CL_LOG(CL_LOG_INFO, "recalculate write buffer timeout time (CL_MS_SND)");
            }
            return return_value;
         }
         if (message->message_snd_pointer == message->message_length) {
            cl_thread_trigger_thread_condition(connection->handler->app_condition, 1);
            message->message_state = CL_MS_READY;
         } else {
            return CL_RETVAL_SEND_ERROR;
         }
      }

      if (message->message_state == CL_MS_READY) {


         connection->statistic->bytes_sent = connection->statistic->bytes_sent + message->message_length;
         connection->statistic->real_bytes_sent = connection->statistic->real_bytes_sent + message->message_length;

         if (connection->connection_state == CL_CONNECTED) {
            int connect_port = 0;
            /* Touch endpoint, he is still active */
            if (cl_com_connection_get_connect_port(connection, &connect_port) == CL_RETVAL_OK) {
               cl_endpoint_list_define_endpoint(cl_com_get_endpoint_list(),
                                                connection->remote,
                                                connect_port,
                                                connection->auto_close_type, false);
            }
         }

         switch (message->message_df) {
            case CL_MIH_DF_CCM:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent connection close message (CCM) to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_SENDING_CCM) {
                     connection->connection_sub_state = CL_COM_WAIT_FOR_CCRM;
                  } else if (connection->connection_sub_state == CL_COM_RECEIVED_CCM) {
                     CL_LOG(CL_LOG_INFO,
                            "now sent a CCM to client, but substate is CL_COM_RECEIVED_CCM, client wants also to disconnect ...");
                  } else {
                     CL_LOG_STR(CL_LOG_ERROR, "Protocol Error: Unexpected substate for CL_CONNECTED connection:",
                                cl_com_get_connection_sub_state(connection));
                  }
               } else {
                  CL_LOG_STR(CL_LOG_ERROR,
                             "Protocol Error: Sent CCM message not in CL_CONNECTED state. Connection state is:",
                             cl_com_get_connection_state(connection));
               }
               break;

            case CL_MIH_DF_CCRM:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent connection close response message (CCRM) to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               if (connection->connection_sub_state == CL_COM_SENDING_CCRM) {
                  connection->connection_sub_state = CL_COM_DONE;   /* CLOSE message */
                  connection->data_write_flag = CL_COM_DATA_NOT_READY;
                  /* This client has been gone forever, remove his port from endpoint list */
                  cl_endpoint_list_undefine_endpoint(cl_com_get_endpoint_list(), connection->remote);
               } else {
                  CL_LOG_STR(CL_LOG_ERROR,
                             "Protocol Error: Sent connection close response message (CCRM) with connection sub state:",
                             cl_com_get_connection_sub_state(connection));
               }
               if (connection->connection_state != CL_CONNECTED) {
                  CL_LOG_STR(CL_LOG_ERROR,
                             "Protocol Error: Sent CCRM message not in CL_CONNECTED state. Connection state is:",
                             cl_com_get_connection_state(connection));
               }
               break;

            case CL_MIH_DF_BIN:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent binary message to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_XML:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent XML message to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_AM:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent acknowledge message (AM) to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_SIM:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent status information message (SIM) to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_SIRM:
               CL_LOG_STR_STR_INT(CL_LOG_INFO, "sent status information response message (SIRM) to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
               break;

            default:
               CL_LOG_STR_STR_INT(CL_LOG_ERROR, "unexpected data format sent to:",
                                  connection->remote->comp_host,
                                  connection->remote->comp_name,
                                  (int) connection->remote->comp_id);
         }
         connection->write_buffer_timeout_time = 0;
         gettimeofday(&message->message_send_time, nullptr);
         cl_com_add_debug_message(connection, nullptr, message);

         /* set last transfer time of connection */
         memcpy(&connection->last_transfer_time, &message->message_send_time, sizeof(struct timeval));
         switch (message->message_df) {
            case CL_MIH_DF_SIM:
               /* don't remove message */
               message->message_state = CL_MS_PROTOCOL; /* wait for SIRM, do not delete message */
               break;

               /* remove messages which don't want an acknoledge */
            default:
               if (message->message_mat == CL_MIH_MAT_NAK) {
                  if (cl_message_list_remove_send(connection, message, 0) == CL_RETVAL_OK) {
                     cl_com_free_message(&message);
#ifdef CL_DO_COMMLIB_DEBUG
                     CL_LOG(CL_LOG_DEBUG,"last sent message removed from send_message_list");
#endif
                  }
               } else {
                  message->message_state = CL_MS_PROTOCOL;  /* wait for ACK, do not delete message */
               }
         } /* switch */

         /* try to find out if there are more messages to send */
         message = nullptr;
         message_list_elem = next_message_list_elem;
         while (message_list_elem != nullptr) {
            if (message_list_elem->message->message_state == CL_MS_PROTOCOL ||
                message_list_elem->message->message_state == CL_MS_READY) {
               message_list_elem = cl_message_list_get_next_elem(message_list_elem);
               continue;
            }
            message = message_list_elem->message;
            break;
         }


         if (message == nullptr) {
            /* no messages to send, data is not ready */
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         }
      }
      send_list_lock.unlock();
   }
   return return_value;
}


/* receive message from host, component, component id from handle */
/** @brief Take the next received message
 *
 * The messages ready mutex, the received message queue and the received message list of a connection are held by
 * scoped guards while a ready message is searched (lock order: mutex, queue, list); none of them is held while the
 * function waits for a message.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param synchron     wait for a message rather than returning at once
 * @param response_mid take only the answer to this message id, or 0 for any
 * @param message      receives the message; the caller frees it
 * @param sender       receives who sent it, may be nullptr
 *
 * @return #CL_RETVAL_OK, #CL_RETVAL_NO_MESSAGE when nothing is waiting, else
 *         a `CL_RETVAL_*` code
 *
 * @note The host and component parameters filter what is taken; leave them
 *       empty to take from any peer.
 */
int cl_commlib_receive_message(cl_com_handle_t *handle,
                               char *un_resolved_hostname,
                               char *component_name,
                               unsigned long component_id,
                               bool synchron,
                               unsigned long response_mid,
                               cl_com_message_t **message,
                               cl_com_endpoint_t **sender) {
   cl_com_connection_t *connection = nullptr;
   cl_message_list_elem_t *message_elem = nullptr;


   long my_timeout = 0;
   int message_sent = 0;
   struct timeval now;
   int leave_reason = CL_RETVAL_OK;
   int message_match = 1;
   int return_value;

   cl_commlib_check_callback_functions();

   if (handle == nullptr || message == nullptr || *message != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (synchron) {
      gettimeofday(&now, nullptr);
      my_timeout = now.tv_sec + handle->synchron_receive_timeout;
   }

   if (un_resolved_hostname != nullptr || component_name != nullptr || component_id != 0) {
      CL_LOG(CL_LOG_DEBUG, "message filtering not supported");
   }

   bool done_on_app_condition_triggered = false;
   do {
      leave_reason = CL_RETVAL_OK;
      /* return if there are no connections in list */

      /* If messages_ready_for_read is > 0 there are messages with state CL_MS_READY in receive
       * message lists for application
       */
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
      if (handle->messages_ready_for_read != 0) {
         cl_app_message_queue_elem_t *app_mq_elem = nullptr;

         /* when accessing a connection from the received_message_queue it is
          * important to hold the messages_ready_mutex lock, because
          * cl_connection_list_destroy_connections_to_close() will also lock
          * the mutex to remove all queue entries referencing to a connection
          * which will be removed. So as long the messages_ready_mutex lock
          * is owned the connection is valid!
          */


         cl::RawListLock received_queue_lock(handle->received_message_queue);
         if (!received_queue_lock.ok()) {
            return received_queue_lock.error();
         }
         app_mq_elem = cl_app_message_queue_get_first_elem(handle->received_message_queue);
         while (app_mq_elem != nullptr) {
            connection = app_mq_elem->rcv_connection;

            /* TODO: filter messages for endpoint, if specified and open connection if necessary  (use cl_commlib_open_connection()) */

            /* try to find complete received message in received message list of this connection */
            cl::RawListLock received_list_lock(connection->received_message_list);
            if (!received_list_lock.ok()) {
               // the messages of this connection are looked at again in the next round
               CL_LOG_STR(CL_LOG_ERROR, "cannot lock received message list:",
                          cl_get_error_text(received_list_lock.error()));
               app_mq_elem = cl_app_message_queue_get_next_elem(app_mq_elem);
               continue;
            }
            message_elem = cl_message_list_get_first_elem(connection->received_message_list);
            while (message_elem) {
               if (message_elem->message->message_state == CL_MS_READY) {
                  message_match = 1;  /* always match the message */

                  /* try to find response for mid */
                  /* TODO: Just return a matching response_mid !!!  0 = match all else match response_id */
                  if (response_mid != 0) {
                     if (message_elem->message->message_response_id != response_mid) {
                        /* if the response_mid parameter is set we can't return this message because
                           the response id is not the same. -> We have to wait for the correct message */
                        if (response_mid > connection->last_send_message_id || connection->last_send_message_id == 0) {
                           CL_LOG(CL_LOG_WARNING, "protocol error: can't wait for unsent message!!!");
                           return CL_RETVAL_PROTOCOL_ERROR;
                        }

                        if (response_mid > message_elem->message->message_response_id) {
                           CL_LOG(CL_LOG_INFO, "protocol error: There is still a lower message id than requested");
                        }

                        message_match = 0;
                     } else {
                        CL_LOG_INT(CL_LOG_INFO, "received response for message id", (int) response_mid);
                     }
                  } else {
                     /* never return a message with response id  when response_mid is 0 */
                     if (message_elem->message->message_response_id != 0) {
                        if (handle->do_shutdown != 2) {
                           CL_LOG_INT(CL_LOG_INFO, "message response id is set for this message:",
                                      (int) message_elem->message->message_response_id);
                           message_match = 0;
                        } else {
                           /* this is handle shutdown mode without returning any message to application */
                           /* cl_commlib_shutdown_handle() has to delete this message */
                           CL_LOG_INT(CL_LOG_WARNING, "returning response message without request:",
                                      (int) message_elem->message->message_response_id);
                        }
                     }
                  }

                  if (message_match == 1) {
                     /* remove message from received message list*/
                     *message = message_elem->message;
                     CL_LOG(CL_LOG_INFO, "fetched message from received message queue");
                     cl_message_list_remove_receive(connection, *message, 0);

                     /* release the message list */
                     received_list_lock.unlock();

                     if (sender != nullptr) {
                        *sender = cl_com_dup_endpoint(connection->remote);
                     }


#ifndef CL_DO_SEND_ACK_AT_COMMLIB_LAYER
                     /* send acknowledge for CL_MIH_MAT_ACK type (application removed message from buffer) */
                     if ( (*message)->message_mat == CL_MIH_MAT_ACK) {
                        cl_commlib_send_ack_message(connection, *message );
                        message_sent = 1;
                     }
#endif /* CL_DO_SEND_ACK_AT_COMMLIB_LAYER */
                     if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
                        message_sent = 1;
                     }
                     handle->last_receive_message_connection = connection;

                     /* decrease counter for ready messages */
                     handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                     cl_app_message_queue_remove(handle->received_message_queue, connection, 0, false);
                     received_queue_lock.unlock();
                     messages_ready_lock.unlock();

                     if (message_sent) {
                        switch (cl_com_create_threads) {
                           case CL_NO_THREAD:
                              CL_LOG(CL_LOG_INFO, "no threads enabled");
                              /* we just want to trigger write , no wait for read*/
                              cl_commlib_trigger(handle, 1);
                              break;
                           case CL_RW_THREAD:
                              /* we just want to trigger write , no wait for read*/
                              CL_LOG(CL_LOG_INFO, "trigger write thread");
                              cl_thread_trigger_event(handle->write_thread);
                              break;
                        }
                     }
                     return CL_RETVAL_OK;
                  }
               }
               /* get next message */
               message_elem = cl_message_list_get_next_elem(message_elem);
            }
            /* unlock message list */
            received_list_lock.unlock();

            app_mq_elem = cl_app_message_queue_get_next_elem(app_mq_elem);
         }
         received_queue_lock.unlock();
         messages_ready_lock.unlock();
         CL_LOG(CL_LOG_INFO, "got no message, but thought there should be one");

         /* cl_commlib_received is used together with cl_commlib_trigger.
            If the received message list is not empty the trigger does not
            sleep and if the desired message is not in the list this
            behaviour would cause the application to use 100% CPU. To
            prevent this we do the core part of the trigger and wait
            for the timeout or till a new message was received */
         if (cl_com_create_threads == CL_RW_THREAD) {
            if (cl_thread_wait_for_thread_condition(handle->app_condition,
                                                handle->select_sec_timeout,
                                                handle->select_usec_timeout) == CL_RETVAL_OK) {
               // @todo CS-1740 The following code would speed up shutdown of qrsh and also of listener threads,
               // but breaks drmaa code - needs further analysis.
#if 0
               // The app_condition is triggered by commlib itself when new messages are received,
               // but also by application code, e.g., to wake up a thread from receiving messages.
               // If the app_condition was triggered, but no new messages were received,
               // we leave the while loop waiting for messages.
               messages_ready_lock.lock();
               if (handle->messages_ready_for_read == 0) {
                  CL_LOG(CL_LOG_INFO, "app_condition has been triggered and no new messages, leaving while loop (1)");
                  //done_on_app_condition_triggered = true;
               }
               messages_ready_lock.unlock();
#endif
            }
         }
      } else {
         messages_ready_lock.unlock();

         /* return if there are no connections in list */
         /* check if it is possible to receive messages */
         if (!handle->service_provider) {
            cl::RawListLock send_queue_lock(handle->send_message_queue);
            if (!send_queue_lock.ok()) {
               return send_queue_lock.error();
            }
            if (cl_connection_list_get_first_elem(handle->send_message_queue) == nullptr) {
               cl::RawListLock connection_list_lock(handle->connection_list);
               if (!connection_list_lock.ok()) {
                  return connection_list_lock.error();
               }
               if (cl_connection_list_get_first_elem(handle->connection_list) == nullptr) {
                  leave_reason = CL_RETVAL_CONNECTION_NOT_FOUND;
               }
            }
         }
      }

      if (synchron) {
         switch (cl_com_create_threads) {
            case CL_NO_THREAD:
               cl_commlib_trigger(handle, 1);
               break;
            case CL_RW_THREAD:
               cl_thread_trigger_event(handle->read_thread);
               return_value = cl_thread_wait_for_thread_condition(handle->app_condition,
                                                                  handle->select_sec_timeout,
                                                                  handle->select_usec_timeout);

               if (return_value == CL_RETVAL_CONDITION_WAIT_TIMEOUT) {
                  CL_LOG(CL_LOG_INFO, "APPLICATION GOT CONDITION WAIT TIMEOUT");
               }
               // @todo CS-1740 The following code would speed up shutdown of qrsh and also of listener threads,
               // but breaks drmaa code - needs further analysis.
#if 0
               if (return_value == CL_RETVAL_OK) {
                  // The app_condition is triggered by commlib itself when new messages are received,
                  // but also by application code, e.g., to wake up a thread from receiving messages.
                  // If the app_condition was triggered, but no new messages were received,
                  // we leave the while loop waiting for messages.
                  messages_ready_lock.lock();
                  if (handle->messages_ready_for_read == 0) {
                     CL_LOG(CL_LOG_INFO, "app_condition has been triggered and no new messages, leaving while loop (2)");
                     done_on_app_condition_triggered = true;
                  }
                  messages_ready_lock.unlock();
               }
#endif
               break;
         }
         /* at this point the handle->connection_list must be unlocked */
         if (leave_reason == CL_RETVAL_CONNECTION_NOT_FOUND) {
            /*
             *  we are no service provider AND we have no connection !
             *  we can't wait for a (possible) new connection, so we return immediately
             */
            return leave_reason;
         }
         gettimeofday(&now, nullptr);
         if (now.tv_sec > my_timeout) {
            return CL_RETVAL_SYNC_RECEIVE_TIMEOUT;
         }
      }
   } while (synchron && !cl_com_get_ignore_timeouts_flag() && !done_on_app_condition_triggered);
   /*
    * when leave_reason is CL_RETVAL_CONNECTION_NOT_FOUND the connection list
    * is empty return this as indication for an error otherwise return
    * CL_RETVAL_NO_MESSAGE to indicate that there is no message available
    */

   if (leave_reason == CL_RETVAL_OK) {
      return CL_RETVAL_NO_MESSAGE;
   }

   return leave_reason;
}

/*
 *   o search for endpoint with matching hostname, component name or component id
 *   o un_resolved_hostname, component_name and component_id can be nullptr or 0
 *   o caller must free returned endpoint list with cl_endpoint_list_cleanup()
 *
 */
/** @brief Find endpoints matching a pattern
 *
 * The connection list and then the global endpoint list are locked by scoped guards while they are searched.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param only_connected skip endpoints that are merely known
 * @param endpoint_list receives the matches; the caller frees the list
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_search_endpoint(cl_com_handle_t *handle,
                               char *un_resolved_hostname, char *component_name, unsigned long component_id,
                               bool only_connected,
                               cl_raw_list_t **endpoint_list) {

   cl_com_connection_t *connection = nullptr;
   cl_connection_list_elem_t *elem = nullptr;
   char *resolved_hostname = nullptr;
   int retval = CL_RETVAL_OK;


   if (handle == nullptr || endpoint_list == nullptr || *endpoint_list != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (un_resolved_hostname != nullptr) {
      retval = cl_com_cached_gethostbyname(un_resolved_hostname, &resolved_hostname, nullptr, nullptr, nullptr);
      if (retval != CL_RETVAL_OK) {
         CL_LOG_STR(CL_LOG_ERROR, "could not resolve host", un_resolved_hostname);
         return retval;
      }
   }

   retval = cl_endpoint_list_setup(endpoint_list, "matching endpoints", 0, 0, true);
   if (retval != CL_RETVAL_OK) {
      sge_free(&resolved_hostname);
      cl_endpoint_list_cleanup(endpoint_list);
      return retval;
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      sge_free(&resolved_hostname);
      cl_endpoint_list_cleanup(endpoint_list);
      return connection_list_lock.error();
   }
   elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (elem) {
      connection = elem->connection;
      elem = cl_connection_list_get_next_elem(elem);

      if (connection->remote != nullptr) {
         if (component_id > 0) {
            if (connection->remote->comp_id == component_id) {
               cl_endpoint_list_define_endpoint(*endpoint_list, connection->remote, 0, connection->auto_close_type,
                                                false);
               continue;
            }
         }
         if (component_name != nullptr && connection->remote->comp_name != nullptr) {
            if (strcasecmp(connection->remote->comp_name, component_name) == 0) {
               cl_endpoint_list_define_endpoint(*endpoint_list, connection->remote, 0, connection->auto_close_type,
                                                false);
               continue;
            }
         }
         if (resolved_hostname != nullptr) {
            if (cl_com_compare_hosts(resolved_hostname, connection->remote->comp_host) == CL_RETVAL_OK) {
               cl_endpoint_list_define_endpoint(*endpoint_list, connection->remote, 0, connection->auto_close_type,
                                                false);
               continue;
            }
         }
      }
   }
   connection_list_lock.unlock();

   if (!only_connected) {
      /* also search in known endpoint list for matching connections */
      cl_raw_list_t *global_endpoint_list = cl_com_get_endpoint_list();

      if (global_endpoint_list != nullptr) {
         cl_endpoint_list_elem_t *endpoint_elem = nullptr;
         cl_endpoint_list_elem_t *act_endpoint_elem = nullptr;

         cl::RawListLock endpoint_list_lock(global_endpoint_list);
         if (!endpoint_list_lock.ok()) {
            sge_free(&resolved_hostname);
            cl_endpoint_list_cleanup(endpoint_list);
            return endpoint_list_lock.error();
         }
         endpoint_elem = cl_endpoint_list_get_first_elem(global_endpoint_list);
         while (endpoint_elem) {
            act_endpoint_elem = endpoint_elem;
            endpoint_elem = cl_endpoint_list_get_next_elem(endpoint_elem);

            if (act_endpoint_elem->endpoint) {
               if (component_id > 0) {
                  if (act_endpoint_elem->endpoint->comp_id == component_id) {
                     cl_endpoint_list_define_endpoint(*endpoint_list,
                                                      act_endpoint_elem->endpoint,
                                                      act_endpoint_elem->service_port,
                                                      act_endpoint_elem->autoclose,
                                                      act_endpoint_elem->is_static);
                     continue;
                  }
               }
               if (component_name != nullptr && act_endpoint_elem->endpoint->comp_name != nullptr) {
                  if (strcmp(act_endpoint_elem->endpoint->comp_name, component_name) == 0) {
                     cl_endpoint_list_define_endpoint(*endpoint_list,
                                                      act_endpoint_elem->endpoint,
                                                      act_endpoint_elem->service_port,
                                                      act_endpoint_elem->autoclose,
                                                      act_endpoint_elem->is_static);
                     continue;
                  }
               }
               if (resolved_hostname != nullptr) {
                  if (cl_com_compare_hosts(resolved_hostname, act_endpoint_elem->endpoint->comp_host) == CL_RETVAL_OK) {
                     cl_endpoint_list_define_endpoint(*endpoint_list,
                                                      act_endpoint_elem->endpoint,
                                                      act_endpoint_elem->service_port,
                                                      act_endpoint_elem->autoclose,
                                                      act_endpoint_elem->is_static);
                     continue;
                  }
               }

            }
         }
      }
   }
   sge_free(&resolved_hostname);
   return CL_RETVAL_OK;
}

/**
 * @brief Format the text of a protocol message into a payload
 *
 * The callers compute the length from the format and its arguments, as the protocol defines it.
 *
 * @param size the length of the text, without the terminating NUL; more than 0
 * @param format the printf() format of the message, e.g. #CL_AM_MESSAGE
 * @param ... its arguments
 * @return the payload of @p size bytes; out of memory terminates the process as sge_malloc() did
 */
[[gnu::format(printf, 2, 3)]] static ocs::ByteBuffer
cl_commlib_format_payload(const unsigned long size, const char *format, ...) {
   ocs::ByteBuffer payload(size + 1);   // room for the NUL vsnprintf() writes; it is not sent
   va_list args;
   va_start(args, format);
   vsnprintf(payload.data(), size + 1, format, args);
   va_end(args);
   payload.resize(size);
   return payload;
}

/**
 * @brief Queue a protocol message (AM, CCM, SIM, SIRM, CCRM) on a connection
 *
 * The send message list of the connection is locked here.
 *
 * @param connection the connection
 * @param payload the text of the message, not empty; taken over
 * @param df the data format of the message, e.g. #CL_MIH_DF_AM
 * @param mid receives the id of the message, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code; nothing is queued then
 */
static int cl_commlib_send_protocol_message(cl_com_connection_t *connection, ocs::ByteBuffer &&payload,
                                            const cl_xml_mih_data_format_t df, unsigned long *mid) {
   cl_com_message_t *protocol_message = nullptr;
   int ret_val = cl_com_setup_message(&protocol_message, connection, std::move(payload), CL_MIH_MAT_NAK, 0, 0);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }
   protocol_message->message_df = df;
   if (mid != nullptr) {
      *mid = protocol_message->message_id;
   }
   ret_val = cl_message_list_append_send(connection, protocol_message, 1);
   if (ret_val != CL_RETVAL_OK) {
      // not queued: the message is still ours (it leaked before CS-3262)
      cl_com_free_message(&protocol_message);
   }
   return ret_val;
}

/**
 * @brief Acknowledge a received message (AM)
 *
 * The connection list is locked by the caller.
 *
 * @param connection the connection the message came in on
 * @param message the message to acknowledge
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_commlib_send_ack_message(cl_com_connection_t *connection, cl_com_message_t *message) {
   if (connection == nullptr || message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const unsigned long ack_message_size = CL_AM_MESSAGE_SIZE + cl_util_get_ulong_number_length(message->message_id);
   auto payload = cl_commlib_format_payload(ack_message_size, CL_AM_MESSAGE, CL_AM_MESSAGE_VERSION,
                                            message->message_id);
   CL_LOG_INT(CL_LOG_INFO, "sending ack for message=", (int) message->message_id);
   return cl_commlib_send_protocol_message(connection, std::move(payload), CL_MIH_DF_AM, nullptr);
}

/**
 * @brief Ask the peer to close the connection (CCM)
 *
 * The connection list is locked by the caller.
 *
 * @param connection the connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_commlib_send_ccm_message(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   auto payload = cl_commlib_format_payload(CL_CCM_MESSAGE_SIZE, CL_CCM_MESSAGE, CL_CCM_MESSAGE_VERSION);
   CL_LOG(CL_LOG_INFO, "sending connection close message");
   return cl_commlib_send_protocol_message(connection, std::move(payload), CL_MIH_DF_CCM, nullptr);
}

/**
 * @brief Ask the peer for its status (SIM)
 *
 * The connection list is locked by the caller.
 *
 * @param connection the connection
 * @param mid receives the id of the message, to match the answer; may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_commlib_send_sim_message(cl_com_connection_t *connection, unsigned long *mid) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   auto payload = cl_commlib_format_payload(CL_SIM_MESSAGE_SIZE, CL_SIM_MESSAGE, CL_SIM_MESSAGE_VERSION);
   CL_LOG(CL_LOG_INFO, "sending information message (SIM)");
   return cl_commlib_send_protocol_message(connection, std::move(payload), CL_MIH_DF_SIM, mid);
}

/**
 * @brief Answer a status request (SIRM)
 *
 * The connection list is locked by the caller.
 *
 * @param connection the connection the SIM came in on
 * @param message the SIM
 * @param starttime when this component started
 * @param runtime how long it has been running
 * @param buffered_read_messages messages received but not read by the application
 * @param buffered_write_messages messages waiting to be sent
 * @param connection_count number of connections
 * @param application_status status the application reports
 * @param infotext text the application reports
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_commlib_send_sirm_message(cl_com_connection_t *connection,
                                        cl_com_message_t *message,
                                        const unsigned long starttime,
                                        const unsigned long runtime,
                                        const unsigned long buffered_read_messages,
                                        const unsigned long buffered_write_messages,
                                        const unsigned long connection_count,
                                        const unsigned long application_status,
                                        const char *infotext) {
   char *xml_infotext = nullptr;

   if (connection == nullptr || message == nullptr || infotext == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const int ret_val = cl_com_transformString2XML(infotext, &xml_infotext);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   unsigned long sirm_message_size = CL_SIRM_MESSAGE_SIZE; /* already contains sizeof version */
   sirm_message_size += cl_util_get_ulong_number_length(message->message_id);
   sirm_message_size += cl_util_get_ulong_number_length(starttime);
   sirm_message_size += cl_util_get_ulong_number_length(runtime);
   sirm_message_size += cl_util_get_ulong_number_length(buffered_read_messages);
   sirm_message_size += cl_util_get_ulong_number_length(buffered_write_messages);
   sirm_message_size += cl_util_get_ulong_number_length(connection_count);
   sirm_message_size += cl_util_get_ulong_number_length(application_status);
   sirm_message_size += strlen(xml_infotext);

   auto payload = cl_commlib_format_payload(sirm_message_size, CL_SIRM_MESSAGE,
                                            CL_SIRM_MESSAGE_VERSION,
                                            message->message_id,
                                            starttime,
                                            runtime,
                                            buffered_read_messages,
                                            buffered_write_messages,
                                            connection_count,
                                            application_status,
                                            xml_infotext);
   sge_free(&xml_infotext);

   CL_LOG_INT(CL_LOG_INFO, "sending SIRM for message=", (int) message->message_id);
   return cl_commlib_send_protocol_message(connection, std::move(payload), CL_MIH_DF_SIRM, nullptr);
}

/**
 * @brief Confirm the close of a connection (CCRM)
 *
 * The connection list is locked by the caller.
 *
 * @param connection the connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_commlib_send_ccrm_message(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   auto payload = cl_commlib_format_payload(CL_CCRM_MESSAGE_SIZE, CL_CCRM_MESSAGE, CL_CCRM_MESSAGE_VERSION);
   CL_LOG(CL_LOG_INFO, "sending connection close response message (CCRM)");
   return cl_commlib_send_protocol_message(connection, std::move(payload), CL_MIH_DF_CCRM, nullptr);
}



/* ack_type:
   CL_MIH_MAT_NAK  = send message and don't expect any acknowledge
   CL_MIH_MAT_ACK  = send message and block till communication partner application has read the message
   CL_MIH_MAT_SYNC = send message and block till communication partner application has processed all message actions (TODO)
*/
/** @brief Has a sent message been acknowledged?
 *
 * The connection list and the send message list of the connection are held by scoped guards while the message is
 * searched; neither is held while the function waits.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param mid      the message id
 * @param do_block wait for the acknowledgement rather than reporting now
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_check_for_ack(cl_com_handle_t *handle, char *un_resolved_hostname, const char *component_name,
                             unsigned long component_id, unsigned long mid, bool do_block) {
   int found_message = 0;
   int message_added = 0;
   cl_connection_list_elem_t *elem = nullptr;
   cl_com_connection_t *connection = nullptr;
   cl_com_endpoint_t receiver;
   cl_message_list_elem_t *message_list_elem = nullptr;
   cl_message_list_elem_t *next_message_list_elem = nullptr;
   cl_com_message_t *message = nullptr;
   int return_value = CL_RETVAL_OK;
   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   int do_stop = 0;

   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   /* check endpoint parameters: un_resolved_hostname, componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }

   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   while (do_stop == 0) {
      found_message = 0;
      /* lock handle connection list */
      cl::RawListLock connection_list_lock(handle->connection_list);
      if (!connection_list_lock.ok()) {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return connection_list_lock.error();
      }

      connection = nullptr;
      elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
      if (elem != nullptr) {
         connection = elem->connection;

         /* check for message acknowledge */
         cl::RawListLock send_list_lock(connection->send_message_list);
         if (!send_list_lock.ok()) {
            sge_free(&unique_hostname);
            sge_free(&(receiver.hash_id));
            return send_list_lock.error();
         }

         message_list_elem = cl_message_list_get_first_elem(connection->send_message_list);
         while (message_list_elem != nullptr && found_message == 0) {
            message = message_list_elem->message;
            next_message_list_elem = cl_message_list_get_next_elem(message_list_elem);
            if (message->message_id == mid) {
               /* found message */
               found_message = 1;
               if (message->message_ack_flag == 1) {
                  cl_message_list_remove_send(connection, message, 0);
                  cl_com_free_message(&message);
                  send_list_lock.unlock();

                  if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
                     message_added = 1;
                  }

                  connection_list_lock.unlock();
                  sge_free(&unique_hostname);
                  sge_free(&(receiver.hash_id));
                  CL_LOG_INT(CL_LOG_INFO, "got message acknowledge:", (int) mid);
                  if (message_added) {
                     switch (cl_com_create_threads) {
                        case CL_NO_THREAD:
                           CL_LOG(CL_LOG_INFO, "no threads enabled");
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger(handle, 1);
                           break;
                        case CL_RW_THREAD:
                           /* we just want to trigger write , no wait for read*/
                           cl_thread_trigger_event(handle->write_thread);
                           break;
                     }
                  }

                  return CL_RETVAL_OK;
               } else {
                  CL_LOG_INT(CL_LOG_INFO, "message is not acknowledged:", (int) mid);
               }
            }
            message_list_elem = next_message_list_elem;
         }
      } else {
         CL_LOG_STR(CL_LOG_ERROR, "can't find connection to:", receiver.comp_host);
         connection_list_lock.unlock();
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_CONNECTION_NOT_FOUND;
      }
      connection_list_lock.unlock();

      if (found_message == 0) {
         CL_LOG_INT(CL_LOG_ERROR, "message not found or removed because of ack timeout", (int) mid);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_MESSAGE_ACK_ERROR; /* message not found or removed because of ack timeout */
      }

      if (do_block) {
         switch (cl_com_create_threads) {
            case CL_NO_THREAD:
               CL_LOG(CL_LOG_INFO, "no threads enabled");
               cl_commlib_trigger(handle, 1);
               break;
            case CL_RW_THREAD:
               cl_thread_wait_for_thread_condition(handle->read_condition,
                                                   handle->select_sec_timeout,
                                                   handle->select_usec_timeout);
               break;
         } /* switch */
      } else {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_MESSAGE_WAIT_FOR_ACK;
      }
   } /* while (1) */
   return CL_RETVAL_UNKNOWN;
}

/** @brief Open a connection to a peer up front
 *
 * Not normally needed - sending to a peer opens the connection on demand.
 *
 * The connection list mutex of the handle is held by a scoped guard for the whole function, so that no other
 * thread opens a connection to the same endpoint; the connection list is locked by a second guard only while it
 * is searched and while the new connection is added. A new connection that cannot be added to the list is closed
 * again and its error returned (CS-3347).
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_open_connection(cl_com_handle_t *handle, const char *un_resolved_hostname, const char *component_name,
                               unsigned long component_id) {

   int ret_val = CL_RETVAL_UNKNOWN;
   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t receiver;
   cl_connection_list_elem_t *elem = nullptr;
   cl_com_connection_t *connection = nullptr;
   cl_com_connection_t *new_con = nullptr;
   cl_com_endpoint_t *remote_endpoint = nullptr;
   cl_com_endpoint_t *local_endpoint = nullptr;

   cl_commlib_check_callback_functions();

   /* check endpoint parameters: un_resolved_hostname , component_name and component_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   CL_LOG_STR(CL_LOG_INFO, "open host           :", un_resolved_hostname);
   CL_LOG_STR(CL_LOG_INFO, "open component_name :", component_name);
   CL_LOG_INT(CL_LOG_INFO, "open component_id   :", (int) component_id);

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   /* resolve hostname */
   ret_val = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname,
                                         &in_addr, nullptr, nullptr);
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(ret_val));
      return ret_val;
   }

   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   /* lock handle mutex, because we don't want to allow more threads to create a new
      connection for the same receiver endpoint */
   ocs::uti::ScopedMutex connection_list_mutex_lock("connection_list_mutex", handle->connection_list_mutex);

   /* lock handle connection list */
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return connection_list_lock.error();
   }
   connection = nullptr;
   elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
   if (elem != nullptr) {
      bool is_open = false;

      /*
       * There is already a connection to the client in the handle connection list. We
       * have to check if the connection is in a state where we can send messages to
       * the connected endpoint or if the connection is going down.
       */
      connection = elem->connection;

      /*
       * Normally once a connection was openend with cl_com_open_connection() the connection
       * is not opened again with cl_commlib_open_connection(). This is not typical and might
       * be caused by a programming error. Therfore we log an error here ...
       */
      CL_LOG_STR(CL_LOG_ERROR, "connection state:    ", cl_com_get_connection_state(connection));
      CL_LOG_STR(CL_LOG_ERROR, "connection sub state:", cl_com_get_connection_sub_state(connection));


      /*
       * Find out if the connection is in a state where the connection will not be removed soon ...
       */
      switch (connection->connection_state) {
         case CL_DISCONNECTED: {
            is_open = false;
            break;
         }
         case CL_OPENING: {
            is_open = true;
            break;
         }
         case CL_ACCEPTING: {
            is_open = true;
            break;
         }
         case CL_CONNECTING: {
            is_open = true;
            break;
         }
         case CL_CONNECTED: {
            switch (connection->connection_sub_state) {
               case CL_COM_WORK: {
                  is_open = true;
                  break;
               }
               case CL_COM_RECEIVED_CCM: {
                  is_open = false;
                  break;
               }
               case CL_COM_SENDING_CCM: {
                  is_open = false;
                  break;
               }
               case CL_COM_WAIT_FOR_CCRM: {
                  is_open = false;
                  break;
               }
               case CL_COM_SENDING_CCRM: {
                  is_open = false;
                  break;
               }
               case CL_COM_DONE: {
                  is_open = false;
                  break;
               }
               default: {
                  CL_LOG(CL_LOG_ERROR, "unexpected sub state");
                  is_open = false;
               }
            }
            break;
         }
         case CL_CLOSING: {
            is_open = false;
            break;
         }
      }

      if (is_open) {
         /*
          * The connection is usable. Due some programming error
          * the cl_commlib_open_connection() was already called for
          * the connection endpoint. Simply log an error and return
          * that the connection is open (return no error).
          */
         CL_LOG(CL_LOG_ERROR, "connection is already open");
         ret_val = CL_RETVAL_OK;
      } else {
         /*
          * The connection is still in list, but will disappear soon.
          * Return error to the caller. The application will have
          * to reopen the connection once it is removed. This happens
          * when a client wants to disconnect (e.g. when a client is
          * going down).
          */
         CL_LOG(CL_LOG_ERROR, "connection is already open, but going down");
         ret_val = CL_RETVAL_CONNECTION_GOING_DOWN;
      }

      connection_list_lock.unlock();
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      receiver.comp_host = nullptr;
      return ret_val;
   }
   connection_list_lock.unlock();

   /*
    * There is no connection to the endpoint in the connection list.
    * Create a new connection ...
    */
   CL_LOG(CL_LOG_INFO, "open new connection");

   ret_val = cl_com_setup_connection(handle, &new_con);
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "could not setup connection");
      cl_com_close_connection(&new_con);
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      receiver.comp_host = nullptr;
      return ret_val;
   }

   /* now open connection to the endpoint */
   local_endpoint = cl_com_dup_endpoint(handle->local);
   remote_endpoint = cl_com_dup_endpoint(&receiver);

   ret_val = cl_com_open_connection(new_con,
                                    handle->open_connection_timeout,
                                    remote_endpoint,
                                    local_endpoint);

   cl_com_free_endpoint(&remote_endpoint);
   cl_com_free_endpoint(&local_endpoint);

   if (ret_val != CL_RETVAL_OK && ret_val != CL_RETVAL_UNCOMPLETE_WRITE) {
      CL_LOG(CL_LOG_ERROR, "could not open connection");
      cl_com_close_connection(&new_con);
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      receiver.comp_host = nullptr;

      return ret_val;
   }
   new_con->handler = handle;


   /* lock connection list */
   if (connection_list_lock.lock() != CL_RETVAL_OK) {
      // not in the list, so nothing else frees the connection
      CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list:", cl_get_error_text(connection_list_lock.error()));
      cl_com_close_connection(&new_con);
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      receiver.comp_host = nullptr;
      return connection_list_lock.error();
   }

   /* Check if this connection is unique */
   elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);

   if (elem == nullptr) {
      /* endpoint is unique, add it to connection list */
      ret_val = cl_connection_list_append_connection(handle->connection_list, new_con, 0);
      connection_list_lock.unlock();
      if (ret_val != CL_RETVAL_OK) {
         // not in the list, so nothing else frees the connection (CS-3347)
         CL_LOG_STR(CL_LOG_ERROR, "can't add opened connection into connection list:", cl_get_error_text(ret_val));
         cl_com_close_connection(&new_con);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         receiver.comp_host = nullptr;

         return ret_val;
      }
   } else {
      if (elem->connection->connection_state != CL_CLOSING) {
         CL_LOG(CL_LOG_INFO, "try to open connection to already connected endpoint");

         connection_list_lock.unlock();
         cl_com_close_connection(&new_con);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         receiver.comp_host = nullptr;

         return CL_RETVAL_OK;
      } else {
         CL_LOG(CL_LOG_ERROR, "client not unique error, can't add opened connection into connection list");
         connection_list_lock.unlock();
         cl_com_close_connection(&new_con);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         receiver.comp_host = nullptr;

         return CL_RETVAL_ENDPOINT_NOT_UNIQUE;
      }
   }

   sge_free(&unique_hostname);
   sge_free(&(receiver.hash_id));
   receiver.comp_host = nullptr;

   CL_LOG(CL_LOG_INFO, "new connection created");
   handle->statistic->new_connections = handle->statistic->new_connections + 1;
   /* unlock connection list */
   connection_list_mutex_lock.unlock();

   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         /* call trigger */
         cl_commlib_trigger(handle, 1);
         break;
      case CL_RW_THREAD:
         /* new connection, trigger read thread and write thread */
         cl_thread_trigger_event(handle->write_thread);
         cl_thread_trigger_event(handle->read_thread);
         break;
   }
   return ret_val;
}

/** @brief Close the connection to a peer
 *
 * The send message queue, the connection list, the received message list of the connection and the messages ready
 * mutex are held by scoped guards only around the regions that use them; none of them is held while the function
 * waits for the removal of the connection.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param return_for_messages refuse to close while messages are unread
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_close_connection(cl_com_handle_t *handle, char *un_resolved_hostname, const char *component_name,
                                unsigned long component_id, bool return_for_messages) {
   int closed = 0;
   int return_value = CL_RETVAL_OK;
   bool trigger_write = false;
   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   cl_com_endpoint_t receiver;
   cl_connection_list_elem_t *elem = nullptr;
   cl_com_connection_t *connection = nullptr;
   cl_app_message_queue_elem_t *mq_elem = nullptr;
   int mq_return_value = CL_RETVAL_OK;

   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }
   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }
   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(return_value));
      return return_value;
   }
   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   /* flush send message queue */
   cl::RawListLock send_queue_lock(handle->send_message_queue);
   if (!send_queue_lock.ok()) {
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return send_queue_lock.error();
   }
   while ((mq_elem = cl_app_message_queue_get_first_elem(handle->send_message_queue)) != nullptr) {
      CL_LOG(CL_LOG_INFO, "flushing send message queue ...");

      mq_return_value = cl_commlib_append_message_to_connection(handle, mq_elem->snd_destination,
                                                                mq_elem->snd_ack_type, std::move(mq_elem->snd_data),
                                                                mq_elem->snd_response_mid, mq_elem->snd_tag,
                                                                nullptr);
      /* remove queue entries */
      cl_raw_list_remove_elem(handle->send_message_queue, mq_elem->raw_elem);
      if (mq_return_value != CL_RETVAL_OK) {
         CL_LOG_STR(CL_LOG_ERROR, "can't send message:", cl_get_error_text(mq_return_value));
         // a payload that was not taken goes with the element
      }
      cl_com_free_endpoint(&(mq_elem->snd_destination));
      ocs::uti::destroy(mq_elem);
   }
   send_queue_lock.unlock();


   /* lock handle connection list */
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return connection_list_lock.error();
   }

   connection = nullptr;
   elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
   if (elem != nullptr) {
      connection = elem->connection;
      if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
         if (connection->connection_state == CL_CONNECTED &&
             connection->connection_sub_state == CL_COM_WORK) {
            cl_commlib_send_ccm_message(connection);
            trigger_write = true;
            connection->connection_sub_state = CL_COM_SENDING_CCM;
            CL_LOG_STR(CL_LOG_WARNING, "closing connection to host:", connection->remote->comp_host);
            CL_LOG_STR(CL_LOG_WARNING, "component name:            ", connection->remote->comp_name);
            CL_LOG_INT(CL_LOG_WARNING, "component id:              ", (int) connection->remote->comp_id);
            closed = 1;
         }
      } else if (connection->data_flow_type == CL_CM_CT_STREAM) {
         CL_LOG(CL_LOG_WARNING, "closing stream connection");
         CL_LOG_STR(CL_LOG_WARNING, "closing connection to host:", connection->remote->comp_host);
         CL_LOG_STR(CL_LOG_WARNING, "component name:            ", connection->remote->comp_name);
         CL_LOG_INT(CL_LOG_WARNING, "component id:              ", (int) connection->remote->comp_id);
         connection->connection_state = CL_CLOSING;
         connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
         closed = 1;
      }
   }

   connection_list_lock.unlock();

   if (trigger_write) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD: {
            CL_LOG(CL_LOG_INFO, "no threads enabled");
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger(handle, 1);
            break;
         }
         case CL_RW_THREAD: {
            /* we just want to trigger write , no wait for read*/
            cl_thread_trigger_event(handle->write_thread);
            break;
         }
      }
   }
   if (closed == 1) {
      /* Wait for removal of connection */
      bool connection_removed = false;
      bool do_return_after_trigger = false;

      while (!connection_removed) {
         connection_removed = true;

         /* is connection still in list ??? */
         if (connection_list_lock.lock() != CL_RETVAL_OK) {
            // the connection is closing already, only the wait for its removal ends here
            sge_free(&unique_hostname);
            sge_free(&(receiver.hash_id));
            return connection_list_lock.error();
         }

         elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
         if (elem != nullptr) {
            cl_message_list_elem_t *message_elem = nullptr;
            cl_message_list_elem_t *current_message_elem = nullptr;

            connection = elem->connection;
            connection_removed = false;

            // a list that cannot be locked is looked at again in the next round
            cl::RawListLock received_list_lock(connection->received_message_list);
            if (received_list_lock.ok() && cl_raw_list_get_elem_count(connection->received_message_list) > 0) {
               message_elem = cl_message_list_get_first_elem(connection->received_message_list);
               while (message_elem) {
                  /* set current message element */
                  current_message_elem = message_elem;

                  /* get next message */
                  message_elem = cl_message_list_get_next_elem(message_elem);

                  if (current_message_elem->message->message_state == CL_MS_READY) {
                     /* there are messages in ready to deliver state for this connection */
                     if (return_for_messages) {
                        do_return_after_trigger = true;
                        break;
                     } else {
                        cl_com_message_t *message = nullptr;

                        /* remove message from received message list*/
                        message = current_message_elem->message;
                        cl_message_list_remove_receive(connection, message, 0);

                        /* decrease counter for ready messages */
                        ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
                        handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                        cl_app_message_queue_remove(handle->received_message_queue, connection, 1, false);
                        messages_ready_lock.unlock();

                        /* delete message */
                        cl_com_free_message(&message);
                     }
                  }
               }

            }
         }
         connection_list_lock.unlock();

         if (!connection_removed) {
            switch (cl_com_create_threads) {
               case CL_NO_THREAD:
                  CL_LOG(CL_LOG_INFO, "no threads enabled");
                  cl_commlib_trigger(handle, 1);
                  break;
               case CL_RW_THREAD:
                  /* we just want to trigger write , no wait for read*/
                  cl_thread_wait_for_thread_condition(handle->read_condition,
                                                      handle->select_sec_timeout,
                                                      handle->select_usec_timeout);
                  break;
            }
         }
         if (do_return_after_trigger) {
            sge_free(&unique_hostname);
            sge_free(&(receiver.hash_id));
            return CL_RETVAL_MESSAGE_IN_BUFFER;
         }
      }
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return CL_RETVAL_OK;
   }
   sge_free(&unique_hostname);
   sge_free(&(receiver.hash_id));
   return CL_RETVAL_CONNECTION_NOT_FOUND;
}

/** @brief Ask a peer how it is doing
 *
 * Sends a SIM and returns the SIRM - this is what `qping` does. The connection list and the send message list of
 * the connection are held by scoped guards while the answer is searched; neither is held while the function waits.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param status receives the peer's answer; the caller frees it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_get_endpoint_status(cl_com_handle_t *handle, char *un_resolved_hostname,
                                   const char *component_name, unsigned long component_id,
                                   cl_com_SIRM_t **status) {
   cl_com_connection_t *connection = nullptr;
   cl_connection_list_elem_t *elem = nullptr;
   int new_message_added = 0;
   unsigned long my_mid = 0;
   int return_value = CL_RETVAL_OK;
   cl_com_endpoint_t receiver;
   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   int found_message = 0;
   int do_stop = 0;
   cl_message_list_elem_t *message_list_elem = nullptr;
   cl_message_list_elem_t *next_message_list_elem = nullptr;

   cl_com_message_t *message = nullptr;

   cl_commlib_check_callback_functions();

   if (handle == nullptr || status == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_PARAMS;
   }

   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   if (*status != nullptr) {
      CL_LOG(CL_LOG_ERROR, "expected empty status pointer address");
      return CL_RETVAL_PARAMS;
   }

   CL_LOG_STR_STR_INT(CL_LOG_INFO, "ping", un_resolved_hostname, component_name, (int) component_id);

   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(return_value));
      return return_value;
   }

   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   return_value = cl_commlib_append_message_to_connection(handle, &receiver, CL_MIH_MAT_UNDEFINED, ocs::ByteBuffer{},
                                                          0, 0, &my_mid);
   /* we return as fast as possible with error */
   if (return_value != CL_RETVAL_OK) {
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return return_value;
   }

   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         CL_LOG(CL_LOG_INFO, "no threads enabled");
         /* trigger write */
         cl_commlib_trigger(handle, 1);
         break;
      case CL_RW_THREAD:
         /* we just want to trigger write , no wait for read*/
         cl_thread_trigger_event(handle->write_thread);
         break;
   }

   CL_LOG_INT(CL_LOG_INFO, "waiting for SIRM with id", (int) my_mid);
   /* TODO (NEW): Check if we can use the function cl_commlib_check_for_ack() to wait for the acknowledge message */
   while (do_stop == 0) {
      found_message = 0;
      /* lock handle connection list */
      cl::RawListLock connection_list_lock(handle->connection_list);
      if (!connection_list_lock.ok()) {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return connection_list_lock.error();
      }

      elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
      if (elem != nullptr) {
         connection = elem->connection;
         /* check for message acknowledge */
         cl::RawListLock send_list_lock(connection->send_message_list);
         if (!send_list_lock.ok()) {
            sge_free(&unique_hostname);
            sge_free(&(receiver.hash_id));
            return send_list_lock.error();
         }

         message_list_elem = cl_message_list_get_first_elem(connection->send_message_list);
         while (message_list_elem != nullptr && found_message == 0) {
            message = message_list_elem->message;
            next_message_list_elem = cl_message_list_get_next_elem(message_list_elem);
            if (message->message_id == my_mid) {
               /* found message */
               found_message = 1;
               if (message->message_sirm != nullptr) {
                  cl_message_list_remove_send(connection, message, 0);
                  *status = message->message_sirm;
                  message->message_sirm = nullptr;
                  cl_com_free_message(&message);
                  send_list_lock.unlock();

                  if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
                     new_message_added = 1;
                  }

                  connection_list_lock.unlock();
                  sge_free(&unique_hostname);
                  sge_free(&(receiver.hash_id));
                  CL_LOG_INT(CL_LOG_INFO, "got SIRM for SIM with id:", (int) my_mid);
                  if (new_message_added) {
                     switch (cl_com_create_threads) {
                        case CL_NO_THREAD:
                           CL_LOG(CL_LOG_INFO, "no threads enabled");
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger(handle, 1);
                           break;
                        case CL_RW_THREAD:
                           /* we just want to trigger write , no wait for read*/
                           cl_thread_trigger_event(handle->write_thread);
                           break;
                     }
                  }
                  return CL_RETVAL_OK;
               } else {
                  CL_LOG_INT(CL_LOG_DEBUG, "still no SRIM for SIM with id", (int) my_mid);
                  /*
                   * This is a workaround when the SIM wasn't send by handle_connection_write()
                   * because of network problems. Here we check the message instert time and
                   * return CL_RETVAL_SEND_TIMEOUT when message wasn't send within ack timeout
                   */
                  if (message->message_state == CL_MS_INIT_SND) {
                     long timeout_time = 0;
                     struct timeval now;
                     /* get current timeout time */
                     gettimeofday(&now, nullptr);

                     CL_LOG_INT(CL_LOG_WARNING, "SIM not send - checking message insert time", (int) my_mid);
                     timeout_time = (message->message_insert_time).tv_sec + connection->handler->acknowledge_timeout;
                     if (timeout_time <= now.tv_sec) {
                        found_message = 2;
                     }
                  }
               }
            }
            message_list_elem = next_message_list_elem;
         }
      } else {
         CL_LOG(CL_LOG_ERROR, "no connection FOUND");
         connection_list_lock.unlock();
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_CONNECTION_NOT_FOUND;
      }
      connection_list_lock.unlock();

      if (found_message == 0) {
         CL_LOG_INT(CL_LOG_ERROR, "SIM not found or removed because of SIRM ack timeout - msg_id was", (int) my_mid);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_MESSAGE_ACK_ERROR; /* message not found or removed because of ack timeout */
      } else if (found_message == 2) {
         CL_LOG_INT(CL_LOG_ERROR, "cannot send SIM - ack timeout reached - msg_id was", (int) my_mid);
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_SEND_TIMEOUT;
      }

      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            CL_LOG(CL_LOG_INFO, "no threads enabled");
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            cl_thread_wait_for_thread_condition(handle->read_condition,
                                                handle->select_sec_timeout,
                                                handle->select_usec_timeout);
            break;
      }
   } /* while(1) */
   return CL_RETVAL_UNKNOWN;
}

/**
 * @brief Add a message, or a SIM, to the send message list of the connection to an endpoint
 *
 * The connection list is locked by a scoped guard. If there is no connection to the endpoint yet, the lock is
 * released, the connection is opened with cl_commlib_open_connection() and the list is locked again.
 *
 * @param handle the handle
 * @param endpoint the receiver
 * @param ack_type the acknowledge type of the message; CL_MIH_MAT_UNDEFINED sends a SIM
 * @param payload the message data, empty for a SIM; moved into the message once it is set up, left untouched if
 *        nothing was set up
 * @param response_mid the id of the message this one answers, or 0
 * @param tag the message tag
 * @param mid receives the id of the new message, may be nullptr
 * @return CL_RETVAL_OK, CL_RETVAL_SEND_ERROR if the connection does not accept messages, else a `CL_RETVAL_*` code
 */
static int cl_commlib_append_message_to_connection(cl_com_handle_t *handle,
                                                   cl_com_endpoint_t *endpoint,
                                                   const cl_xml_ack_type_t ack_type,
                                                   ocs::ByteBuffer &&payload,
                                                   const unsigned long response_mid,
                                                   const unsigned long tag,
                                                   unsigned long *mid) {

   cl_com_connection_t *connection = nullptr;
   cl_connection_list_elem_t *elem = nullptr;
   cl_com_message_t *message = nullptr;
   int return_value = CL_RETVAL_OK;
   int message_type = 0; /* 0 = standard message , 1 = SIM message */

   if (ack_type == CL_MIH_MAT_UNDEFINED) {
      /* If ack_type == CL_MIH_MAT_UNDEFINED we send a SIM to the endpoint */
      if (!payload.empty()) {
         CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }
      message_type = 1;
   } else {
      if (payload.empty()) {
         CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }
      message_type = 0;
   }

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   if (endpoint == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   if (endpoint->comp_id == 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   if (handle->do_shutdown != 0) {
      CL_LOG(CL_LOG_WARNING, "handle is going down, don't send message");
      return CL_RETVAL_HANDLE_SHUTDOWN_IN_PROGRESS;
   }

   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      // the message is not added, the caller keeps it
      return connection_list_lock.error();
   }
   elem = cl_connection_list_get_elem_endpoint(handle->connection_list, endpoint);
   if (elem == nullptr) {
      /*
       * This code only is executed when the message
       * was NOT added to the connection
       */
      connection_list_lock.unlock();
      CL_LOG_STR_STR_INT(CL_LOG_INFO, "cannot add message - will open connection to:",
                         endpoint->comp_host, endpoint->comp_name, (int) endpoint->comp_id);

      /* (re)open connection and try to add message again (only one try) */
      /* TODO (NEW): We might want to handle over a flag if open connection should lock the list, because we already have the lock */
      return_value = cl_commlib_open_connection(handle, endpoint->comp_host, endpoint->comp_name, endpoint->comp_id);
      if (return_value != CL_RETVAL_OK) {
         CL_LOG_STR(CL_LOG_ERROR, "cl_commlib_open_connection() returned: ", cl_get_error_text(return_value));
         CL_LOG_STR_STR_INT(CL_LOG_INFO, "cannot open connection to:",
                            endpoint->comp_host, endpoint->comp_name, (int) endpoint->comp_id);
         return return_value;
      }

      if (connection_list_lock.lock() != CL_RETVAL_OK) {
         // the message is not added, the caller keeps it
         return connection_list_lock.error();
      }
      elem = cl_connection_list_get_elem_endpoint(handle->connection_list, endpoint);
      /* we cannot send the message */
      if (elem == nullptr) {
         /* we can not open the connection, return send error */
         connection_list_lock.unlock();
         CL_LOG_STR_STR_INT(CL_LOG_ERROR, "cannot get connection pointer for:",
                            endpoint->comp_host, endpoint->comp_name, (int) endpoint->comp_id);
         return CL_RETVAL_SEND_ERROR;
      }
   }

   connection = elem->connection;

   /*
    * If message shall be sent to a client without access, don't send a message to it
    */
   if (connection->was_accepted &&
       connection->crm_state != CL_CRM_CS_UNDEFINED &&
       connection->crm_state != CL_CRM_CS_CONNECTED) {
      CL_LOG_STR_STR_INT(CL_LOG_ERROR, "ignore connection in unexpected connection state:",
                         connection->remote->comp_host,
                         connection->remote->comp_name,
                         (int) connection->remote->comp_id);
      return CL_RETVAL_SEND_ERROR;
   }

   if (connection->connection_state == CL_CLOSING) {
      /*
        * Connection is in closing state
        * we will not send new messages to the client
        */
      CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                         "connection is closing - will not send new messages to:",
                         connection->remote->comp_host,
                         connection->remote->comp_name,
                         (int) connection->remote->comp_id);
      return CL_RETVAL_SEND_ERROR;
   }

   if (connection->connection_state == CL_CONNECTED) {
      switch (connection->connection_sub_state) {
         case CL_COM_WORK: {
            /*
             * sending messages is ok
             */
            break;
         }
         case CL_COM_RECEIVED_CCM: {
            /*
             * sending messages is ok if we only have received
             * a CCM from the client.
             */
            break;
         }
         case CL_COM_WAIT_FOR_CCRM: {
            /*
              * If we are waiting for a connection close message response
              * we will not send new messages to the client
              */
            CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                               "wait for CCRM - will not send new messages to:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_SENDING_CCRM: {
            /*
              * If we are sending a CCRM we
              * we will not send new messages to the client
              */
            CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                               "sending CCRM - will not send new messages to:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_DONE: {
            /*
              * Connection is not in work state anymore
              * we will not send new messages to the client
              */
            CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                               "connection is removed - will not send new messages to:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_SENDING_CCM: {
            /*
              * If we are sending ccm message to a client
              *  message we will not send new messages to the client
              */
            CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                               "sending a CCM - will not send new messages to:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         default: {
            CL_LOG_STR_STR_INT(CL_LOG_ERROR,
                               "unexpected CL_CONNECTED sub state for client:",
                               connection->remote->comp_host,
                               connection->remote->comp_name,
                               (int) connection->remote->comp_id);
            return CL_RETVAL_UNKNOWN;
         }
      }
   }

   /*
    * If there is a response mid we check if it is a valid one
    */
   if (response_mid > 0 && response_mid > connection->last_received_message_id) {
      CL_LOG_INT(CL_LOG_ERROR, "last_received_message_id:", (int) connection->last_received_message_id);
      CL_LOG_INT(CL_LOG_ERROR, "last_send_message_id    :", (int) connection->last_send_message_id);
      CL_LOG_INT(CL_LOG_ERROR, "response_mid to send    :", (int) response_mid);

      CL_LOG(CL_LOG_ERROR, "Protocol error: haven't received such a high message id till now");
      return CL_RETVAL_PROTOCOL_ERROR;
   }

   /*
    * here we add the message to the connection
    */
   if (message_type == 0) {
      /*
       * Adding standard message to connection
       */
      CL_LOG_STR_STR_INT(CL_LOG_INFO, "sending application message to:", connection->remote->comp_host,
                         connection->remote->comp_name, (int) connection->remote->comp_id);

      /* Setup message object */
      return_value = cl_com_setup_message(&message, connection, std::move(payload), ack_type, response_mid, tag);
      if (return_value != CL_RETVAL_OK) {
         return return_value;
      }

      /* Add message obj to message send list of connection */
      return_value = cl_message_list_append_send(connection, message, 1);
      if (return_value != CL_RETVAL_OK) {
         // not queued: the message and the payload it took over are freed here
         cl_com_free_message(&message);
         return return_value;
      }

      /* If caller is interested in message id set it! */
      if (mid != nullptr) {
         *mid = message->message_id;
      }
   } else if (message_type == 1) {
      /*
        * Adding SIM message
        */
      CL_LOG_STR_STR_INT(CL_LOG_INFO, "sending SIM to:", connection->remote->comp_host,
                         connection->remote->comp_name, (int) connection->remote->comp_id);

      /* create sim message, add it to send message list, set mid */
      return_value = cl_commlib_send_sim_message(connection, mid);
      if (return_value != CL_RETVAL_OK) {
         return return_value;
      }
   } else {
      /* This would be a programm error (unsupported message type in this function) */
      CL_LOG_INT(CL_LOG_ERROR, "unknown message type used: ", message_type);
      return CL_RETVAL_UNKNOWN;
   }

   /* Here we can say that the message was added */
   return return_value;
}

/** @brief Send a message
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param ack_type    whether and when the peer acknowledges
 * @param payload     the payload, not empty; see the note below
 * @param mid         receives the id given to this message, may be nullptr
 * @param response_mid the message id this one answers, or 0
 * @param tag         the application's own tag, passed through untouched
 * @param wait_for_ack block until the acknowledgement arrives
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 *
 * @note The commlib **takes the payload over** (CS-3262) once the arguments are checked: if the call returns
 *       #CL_RETVAL_PARAMS (undefined ack type, empty payload), #CL_RETVAL_HANDLE_NOT_FOUND or
 *       #CL_RETVAL_UNKNOWN_ENDPOINT for the arguments, @p payload is left untouched; on every other return it is
 *       empty afterwards, also on an error. A caller that keeps its bytes passes a copy,
 *       `ocs::ByteBuffer::copy_of(bytes, size)`.
 */
int cl_commlib_send_message(cl_com_handle_t *handle,
                            const char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                            const cl_xml_ack_type_t ack_type,
                            ocs::ByteBuffer &&payload,
                            unsigned long *mid,
                            const unsigned long response_mid,
                            const unsigned long tag,
                            const bool wait_for_ack) {
   int return_value = CL_RETVAL_OK;
   char *unique_hostname = nullptr;
   struct in_addr in_addr;

   /*
    * Check callback functions a thread from application is calling this function.
    * This means that the thread is initialized in application context.
    */
   cl_commlib_check_callback_functions();

   /* check acknowledge method */
   if (ack_type == CL_MIH_MAT_UNDEFINED || payload.empty()) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   // from here on the payload is ours, also on an error: it is freed when help_data goes out of scope
   ocs::ByteBuffer help_data = std::move(payload);

   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(return_value));
      return return_value;
   }

   /*
    *  The send_message_queue can only be used if the following parameters are not requested
    *  by the user:
    *
    *  - mid != nullptr               : The caller wants the message id which can't be set before
    *                                the message is added to the connection's message list
    *
    *  - wait_for_ack is true   : The caller wants to wait for the response, we have to do
    *                                the transaction at once
    *
    */
   if (mid == nullptr && !wait_for_ack && cl_com_create_threads != CL_NO_THREAD) {
      cl_com_endpoint_t *destination_endpoint = nullptr;
      CL_LOG_STR_STR_INT(CL_LOG_INFO, "add message into send queue for:      ", unique_hostname, component_name,
                         (int) component_id);

      /* create endpoint structure */
      destination_endpoint = cl_com_create_endpoint(unique_hostname, component_name, component_id, &in_addr);
      sge_free(&unique_hostname);
      unique_hostname = nullptr;
      if (destination_endpoint == nullptr) {
         return CL_RETVAL_MALLOC;
      }
      return_value = cl_app_message_queue_append(handle->send_message_queue, nullptr,
                                                 destination_endpoint, ack_type,
                                                 std::move(help_data), response_mid, tag, 1);
      if (return_value != CL_RETVAL_OK) {
         CL_LOG(CL_LOG_ERROR, cl_get_error_text(return_value));
         // nothing was queued: the endpoint is still ours (CS-3365), the payload went with the element
         cl_com_free_endpoint(&destination_endpoint);
         return return_value;
      }
      /* trigger write thread. He can also add the messages to the send lists */
      cl_thread_trigger_event(handle->write_thread);
   } else {
      CL_LOG_STR_STR_INT(CL_LOG_INFO, "add new message for:      ", unique_hostname, component_name,
                         (int) component_id);

      /* setup endpoint */
      cl_com_endpoint_t receiver;
      receiver.comp_host = unique_hostname;
      receiver.comp_name = component_name;
      receiver.comp_id = component_id;
      receiver.addr.s_addr = in_addr.s_addr;
      receiver.hash_id = cl_create_endpoint_string(&receiver);
      if (receiver.hash_id == nullptr) {
         sge_free(&unique_hostname);
         return CL_RETVAL_MALLOC;
      }

      unsigned long my_mid = 0;
      return_value = cl_commlib_append_message_to_connection(handle, &receiver, ack_type, std::move(help_data),
                                                             response_mid, tag, &my_mid);
      /* We return as fast as possible */
      if (return_value != CL_RETVAL_OK) {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return return_value;
      }

      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            CL_LOG(CL_LOG_INFO, "no threads enabled");
            /* trigger write */
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            /* we just want to trigger write , no wait for read*/
            cl_thread_trigger_event(handle->write_thread);
            break;
      }

      if (mid != nullptr) {
         *mid = my_mid;
      }

      if (ack_type == CL_MIH_MAT_NAK) {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_OK;
      }

      if (!wait_for_ack) {
         sge_free(&unique_hostname);
         sge_free(&(receiver.hash_id));
         return CL_RETVAL_OK;
      }

      CL_LOG_INT(CL_LOG_INFO, "message acknowledge expected, waiting for ack", (int) my_mid);
      return_value = cl_commlib_check_for_ack(handle, receiver.comp_host, component_name, component_id, my_mid, true);
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));

   }
   return return_value;
}

/** @brief When anything last arrived from a peer
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param message_time receives the time
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_get_last_message_time(cl_com_handle_t *handle,
                                     const char *un_resolved_hostname, const char *component_name,
                                     unsigned long component_id,
                                     unsigned long *message_time) {

   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   int return_value;
   cl_com_endpoint_t receiver;

   /* set time to 0 if endpoint not found, otherwise return last communication time */
   /* otherwise return error */
   if (message_time != nullptr) {
      *message_time = 0;
   }

   if (handle == nullptr || un_resolved_hostname == nullptr || component_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (component_id == 0) {
      CL_LOG(CL_LOG_ERROR, "component id 0 is not allowed");
      return CL_RETVAL_PARAMS;
   }

   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }

   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = (char *) component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   return_value = cl_endpoint_list_get_last_touch_time(cl_com_get_endpoint_list(), &receiver, message_time);
   if (message_time != nullptr) {
      CL_LOG_STR(CL_LOG_DEBUG, "host              :", receiver.comp_host);
      CL_LOG_STR(CL_LOG_DEBUG, "component         :", receiver.comp_name);
      CL_LOG_INT(CL_LOG_DEBUG, "last transfer time:", (int) *message_time);
   }

   sge_free(&unique_hostname);
   sge_free(&(receiver.hash_id));

   return return_value;
}

/** @brief When the connection to a peer was established
 *
 * The connection list mutex and the connection list are held by scoped guards while the connection is searched.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param connect_time receives the time
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_get_connect_time(cl_com_handle_t *handle,
                                const char *un_resolved_hostname, const char *component_name,
                                unsigned long component_id,
                                unsigned long *connect_time) {

   char *unique_hostname = nullptr;
   struct in_addr in_addr;
   int return_value = CL_RETVAL_UNKNOWN;
   cl_com_endpoint_t receiver;
   cl_com_connection_t *connection = nullptr;
   cl_connection_list_elem_t *elem = nullptr;

   if (handle == nullptr || un_resolved_hostname == nullptr || component_name == nullptr || connect_time == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* set time to 0 if endpoint not found */
   *connect_time = 0;

   if (component_id == 0) {
      CL_LOG(CL_LOG_ERROR, "component id 0 is not allowed");
      return CL_RETVAL_PARAMS;
   }

   /* resolve hostname */
   return_value = cl_com_cached_gethostbyname(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }

   /* setup endpoint */
   receiver.comp_host = unique_hostname;
   receiver.comp_name = (char *) component_name;
   receiver.comp_id = component_id;
   receiver.addr.s_addr = in_addr.s_addr;
   receiver.hash_id = cl_create_endpoint_string(&receiver);
   if (receiver.hash_id == nullptr) {
      sge_free(&unique_hostname);
      return CL_RETVAL_MALLOC;
   }

   ocs::uti::ScopedMutex connection_list_mutex_lock("connection_list_mutex", handle->connection_list_mutex);
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      sge_free(&unique_hostname);
      sge_free(&(receiver.hash_id));
      return connection_list_lock.error();
   }
   connection = nullptr;
   elem = cl_connection_list_get_elem_endpoint(handle->connection_list, &receiver);
   if (elem != nullptr) {
      connection = elem->connection;
      if (connection->connection_state == CL_CONNECTED &&
          connection->connection_sub_state == CL_COM_WORK) {
         *connect_time = (unsigned long) (connection->connection_connect_time).tv_sec;
         return_value = CL_RETVAL_OK;
      }
   }
   connection_list_lock.unlock();
   connection_list_mutex_lock.unlock();

   sge_free(&unique_hostname);
   sge_free(&(receiver.hash_id));

   return return_value;
}

/* This thread is used for commlib specific calls (e.g. hostlist refresh) */
static void *cl_com_trigger_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* set thread config data */
   if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   CL_LOG(CL_LOG_INFO, "starting initialization ...");

   ret_val = CL_RETVAL_OK;
   if (ret_val != CL_RETVAL_OK) {
      do_exit = 1;
   }

   /* thread init done, trigger startup conditon variable*/
   cl_thread_func_startup(thread_config);
   CL_LOG(CL_LOG_INFO, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      cl_thread_func_testcancel(thread_config);

      CL_LOG(CL_LOG_INFO, "trigger host list refresh ...");
      cl_com_host_list_refresh(cl_com_get_host_list());
      cl_com_endpoint_list_refresh(cl_com_get_endpoint_list());

      CL_LOG(CL_LOG_INFO, "wait for event ...");
      if ((ret_val = cl_thread_wait_for_event(thread_config, 1, 0)) != CL_RETVAL_OK) {  /* nothing to do */
         switch (ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               CL_LOG(CL_LOG_INFO, "condition wait timeout");
               break;
            default:
               CL_LOG_STR(CL_LOG_INFO, ">got error<: ", cl_get_error_text(ret_val));
               do_exit = 1;
         }
      }
   }

   CL_LOG(CL_LOG_INFO, "exiting ...");
   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}

/**
 * @brief Main function of the service thread of a handle
 *
 * Updates the statistics, serves the debug clients and cleans up the application message queue, then waits for
 * the next event. In debug builds (CL_DO_COMMLIB_DEBUG) the thread list is locked by a scoped guard while it is
 * checked for threads that did not reach a cancellation point for 15 seconds.
 *
 * @param t_conf the cl_thread_settings_t of the thread
 * @return nullptr
 */
static void *cl_com_handle_service_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   cl_com_handle_t *handle = nullptr;


   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* set thread config data */
   if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   CL_LOG(CL_LOG_INFO, "starting initialization ...");

   /* get handle from thread_config */
   handle = (cl_com_handle_t *) thread_config->thread_user_data;

   /* thread init done, trigger startup conditon variable*/
   cl_thread_func_startup(thread_config);
   CL_LOG(CL_LOG_INFO, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      cl_thread_func_testcancel(thread_config);

#ifdef CL_DO_COMMLIB_DEBUG
                                                                                                                              {
         struct timeval now;
         cl_thread_list_elem_t* elem = nullptr;

         gettimeofday(&now,nullptr);

         cl::RawListLock thread_list_lock(cl_com_thread_list);
         elem = thread_list_lock.ok() ? cl_thread_list_get_first_elem(cl_com_thread_list) : nullptr;
         while(elem) {
            if (elem->thread_config->thread_last_cancel_test_time.tv_sec + 15 < now.tv_sec ) {
               CL_LOG_STR(CL_LOG_ERROR,"POSSIBLE DEADLOCK DETECTED (thread_list) => ",elem->thread_config->thread_name);
            }
            elem = cl_thread_list_get_next_elem(elem);
         }
      }
#endif /* CL_DO_COMMLIB_DEBUG */

      /* we don't want to force statistics update every one second */
      cl_commlib_calculate_statistic(handle, false, 1);
      /* ceck for debug clients */
      cl_commlib_handle_debug_clients(handle, true);
      /* do received message queue cleanup every second */

      /* check for message timeouts in application message queue */
      cl_commlib_app_message_queue_cleanup(handle);

      /* there is nothing to do, wait for events */
      CL_LOG(CL_LOG_INFO, "wait for event ...");
      if ((ret_val = cl_thread_wait_for_event(thread_config, handle->select_sec_timeout,
                                              handle->select_usec_timeout)) != CL_RETVAL_OK) {
         switch (ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               CL_LOG(CL_LOG_INFO, "condition wait timeout");
               break;
            default:
               CL_LOG_STR(CL_LOG_INFO, ">got error<: ", cl_get_error_text(ret_val));
               do_exit = 1;
         }
      }
      cl_thread_clear_events(thread_config);
   }

   CL_LOG(CL_LOG_INFO, "exiting ...");

   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}

static void cl_thread_read_write_thread_cleanup_function(cl_thread_settings_t *thread_config) {
   if (thread_config != nullptr) {
      /*
       *  If we used the poll() implementation the poll array struct has
       *  to be freed.
       */
      cl_com_thread_data_t *thread_data = nullptr;
      if (thread_config->thread_user_data != nullptr) {
         cl_com_poll_t *poll_handle = nullptr;
         thread_data = (cl_com_thread_data_t *) thread_config->thread_user_data;
         poll_handle = thread_data->poll_handle;
         cl_com_free_poll_array(poll_handle);
         sge_free(&poll_handle);
         /* no need to free thread_data->handle, it's freed when handle goes down */
         sge_free(&thread_data);
         thread_config->thread_user_data = nullptr;
      }
      CL_LOG(CL_LOG_INFO, "thread user data cleanup done");
   }
}

/**
 * @brief Main function of the read thread of a handle
 *
 * Flushes the send message queue, polls the connections for reading and reads them. The send message queue and
 * the connection list are locked by scoped guards, each only during its part of a loop round.
 *
 * @param t_conf the cl_thread_settings_t of the thread
 * @return nullptr
 */
static void *cl_com_handle_read_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int return_value;
   int do_exit = 0;
   int wait_for_events = 1;
   cl_app_message_queue_elem_t *mq_elem = nullptr;
   int mq_return_value = CL_RETVAL_OK;
   int message_received = 0;
   int trigger_write_thread = 0;
   cl_connection_list_elem_t *elem = nullptr;
   char tmp_string[1024];
   struct timeval now;
   cl_com_handle_t *handle = nullptr;
   cl_com_thread_data_t *thread_data = nullptr;
   cl_com_poll_t *poll_handle = nullptr;

   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* get handle from thread_config */
   thread_data = (cl_com_thread_data_t *) thread_config->thread_user_data;
   handle = thread_data->handle;
   poll_handle = thread_data->poll_handle;

   /* thread init */
   if (cl_thread_func_startup(thread_config) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "thread setup error");
      do_exit = 1;
   }

   CL_LOG(CL_LOG_INFO, "starting main loop ...");

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "got no handle pointer! Exit ...");
      do_exit = 1;
   }

   /* ok, thread main */
   while (do_exit == 0) {
      wait_for_events = 1;
      trigger_write_thread = 0;
      message_received = 0;

      cl_thread_func_testcancel(thread_config);

      /* check number of connections */
      cl_commlib_check_connection_count(handle);

      cl_connection_list_destroy_connections_to_close(handle);

      // a queue that cannot be locked is flushed in a later round
      cl::RawListLock send_queue_lock(handle->send_message_queue);
      while (send_queue_lock.ok() &&
             (mq_elem = cl_app_message_queue_get_first_elem(handle->send_message_queue)) != nullptr) {
         mq_return_value = cl_commlib_append_message_to_connection(handle, mq_elem->snd_destination,
                                                                   mq_elem->snd_ack_type, std::move(mq_elem->snd_data),
                                                                   mq_elem->snd_response_mid, mq_elem->snd_tag,
                                                                   nullptr);
         /* remove queue entries */
         cl_raw_list_remove_elem(handle->send_message_queue, mq_elem->raw_elem);
         if (mq_return_value != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "can't send message:", cl_get_error_text(mq_return_value));
            // a payload that was not taken goes with the element
         }
         cl_com_free_endpoint(&(mq_elem->snd_destination));
         ocs::uti::destroy(mq_elem);
      }
      send_queue_lock.unlock();

      ret_val = cl_com_open_connection_request_handler(poll_handle, handle, handle->select_sec_timeout,
                                                       handle->select_usec_timeout, CL_R_SELECT);
      switch (ret_val) {
         case CL_RETVAL_SELECT_TIMEOUT:
            CL_LOG(CL_LOG_INFO, "got select timeout");
            wait_for_events = 0;
            break;
         case CL_RETVAL_SELECT_INTERRUPT:
            CL_LOG(CL_LOG_WARNING, "got select interrupt");
            wait_for_events = 0;
            break;
         case CL_RETVAL_NO_SELECT_DESCRIPTORS:
            CL_LOG(CL_LOG_INFO, "no select descriptors");
            wait_for_events = 1;
            break;
         case CL_RETVAL_OK:
            /* do not wait for events, because we do select */
            wait_for_events = 0;
            break;
         default:
            CL_LOG_STR(CL_LOG_ERROR, "got error:", cl_get_error_text(ret_val));
            break;
      }


      cl::RawListLock connection_list_lock(handle->connection_list);
      if (!connection_list_lock.ok()) {
         // no connection is read in this round
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list:", cl_get_error_text(connection_list_lock.error()));
      }
      /* read messages */
      elem = connection_list_lock.ok() ? cl_connection_list_get_first_elem(handle->connection_list) : nullptr;
      gettimeofday(&now, nullptr);

      while (elem) {
         switch (elem->connection->connection_state) {

            case CL_DISCONNECTED: {
               /* open connection if there are messages to send */
               if (cl_raw_list_get_elem_count(elem->connection->send_message_list) > 0) {
                  CL_LOG(CL_LOG_INFO, "setting connection state to CL_OPENING");
                  elem->connection->connection_state = CL_OPENING;
               }
               break;
            }

            case CL_OPENING: {
               /* trigger connect */
               if (elem->connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = cl_com_open_connection(elem->connection, handle->open_connection_timeout, nullptr, nullptr);
                  if (return_value != CL_RETVAL_OK && return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                     CL_LOG_STR(CL_LOG_ERROR, "could not open connection:", cl_get_error_text(return_value));
                     elem->connection->connection_state = CL_CLOSING;
                     elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
                  if (return_value != CL_RETVAL_OK && cl_com_get_ignore_timeouts_flag()) {
                     CL_LOG(CL_LOG_WARNING, "setting connection state to closing");
                     elem->connection->connection_state = CL_CLOSING;
                     elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               } else {
                  /* check timeouts */
                  if (elem->connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->read_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        CL_LOG(CL_LOG_ERROR, "read timeout for connection opening");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (elem->connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->write_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        CL_LOG(CL_LOG_ERROR, "write timeout for connection opening");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_ACCEPTING: {
               int return_value;
               if (elem->connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = cl_com_connection_complete_accept(elem->connection, handle->open_connection_timeout);
                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        CL_LOG_STR(CL_LOG_ERROR, "connection accept error:", cl_get_error_text(return_value));
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     } else if (cl_com_get_ignore_timeouts_flag()) {
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     elem->connection->connection_state = CL_CONNECTING;
                     elem->connection->connection_sub_state = CL_COM_READ_INIT;
                     elem->connection->data_read_flag = CL_COM_DATA_NOT_READY;
                  }
               } else {
                  /* check timeouts */
                  if (elem->connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->read_buffer_timeout_time) {
                        CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (elem->connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->write_buffer_timeout_time) {
                        CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_CONNECTING: {
               if (elem->connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = cl_com_connection_complete_request(handle->connection_list, elem,
                                                                    handle->open_connection_timeout, CL_R_SELECT);

                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        CL_LOG_STR(CL_LOG_ERROR, "connection establish error:", cl_get_error_text(return_value));
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     } else if (cl_com_get_ignore_timeouts_flag()) {
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (elem->connection->connection_state == CL_CONNECTED) {
                     cl_commlib_finish_request_completeness(elem->connection);
                     /* connection is now in connect state, do select before next reading */
                     elem->connection->data_read_flag = CL_COM_DATA_NOT_READY;
                  }
               } else {
                  /* check timeouts */
                  if (elem->connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->read_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        CL_LOG(CL_LOG_ERROR, "read timeout for connection completion");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (elem->connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->write_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        CL_LOG(CL_LOG_ERROR, "write timeout for connection completion");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_CONNECTED: {

               /* check ack timeouts */
               return_value = cl_commlib_handle_connection_ack_timeouts(elem->connection);

               if (elem->connection->data_read_flag == CL_COM_DATA_READY &&
                   elem->connection->connection_sub_state != CL_COM_DONE) {
                  return_value = cl_commlib_handle_connection_read(elem->connection);
                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                        CL_LOG_STR(CL_LOG_ERROR, "read from connection: setting close flag! Reason:",
                                   cl_get_error_text(return_value));
                        snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                                 elem->connection->remote->comp_host,
                                 elem->connection->remote->comp_name,
                                 elem->connection->remote->comp_id);
                        cl_commlib_push_application_error(CL_LOG_ERROR, return_value, tmp_string);
                     } else if (cl_com_get_ignore_timeouts_flag()) {
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  message_received = 1;
               } else {
                  /* check timeouts */
                  if (elem->connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= elem->connection->read_buffer_timeout_time) {
                        CL_LOG(CL_LOG_ERROR, "connection read timeout");
                        elem->connection->connection_state = CL_CLOSING;
                        elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (elem->connection->connection_sub_state == CL_COM_DONE &&
                      elem->connection->data_read_flag == CL_COM_DATA_READY) {
                     CL_LOG_STR_STR_INT(CL_LOG_INFO,
                                        "connection_sub_state is CL_COM_DONE - will not read from:",
                                        elem->connection->remote->comp_host,
                                        elem->connection->remote->comp_name,
                                        (int) elem->connection->remote->comp_id);
                  }
               }
               cl_com_handle_ccm_process(elem->connection);
               break;
            }
            case CL_CLOSING: {
               /* This is for compiler warnings. Some compilers warn if not all enums are used in
                * a switch without default case */
               break;
            }
         } /* end of switch */

         if (elem->connection->data_write_flag == CL_COM_DATA_READY) {
            /* there is data to write, trigger write thread */
            trigger_write_thread = 1;
         }

         elem = cl_connection_list_get_next_elem(elem);
      }
      connection_list_lock.unlock();

      /* look for read_ready external file descriptors and call their callback functions */
      if (cl_com_trigger_external_fds(handle, CL_R_SELECT)) {
         message_received = 1;
      }


      /* check for new connections */
      if (handle->service_provider &&
          handle->service_handler->data_read_flag == CL_COM_DATA_READY) {

         /* we have a new connection request */
         cl_com_connection_t *new_con = nullptr;
         cl_com_connection_request_handler(handle->service_handler, &new_con);
         if (new_con != nullptr) {
            /* got new connection request */
            new_con->handler = handle->service_handler->handler;
            CL_LOG(CL_LOG_INFO, "adding new client");
            gettimeofday(&now, nullptr);
            new_con->read_buffer_timeout_time = now.tv_sec + handle->open_connection_timeout;
            if (const int append_ret = cl_connection_list_append_connection(handle->connection_list, new_con, 1);
                append_ret != CL_RETVAL_OK) {
               // not in the list, so nothing else closes the accepted connection (CS-3347)
               CL_LOG_STR(CL_LOG_ERROR, "can't add new client connection into connection list:",
                          cl_get_error_text(append_ret));
               cl_com_close_connection(&new_con);
            }
            handle->statistic->new_connections = handle->statistic->new_connections + 1;
            new_con = nullptr;
         }
      }

      if (trigger_write_thread != 0) {
         cl_thread_trigger_event(handle->write_thread);
      }

      /* trigger threads which are waiting for read_condition when
         we will do a wait by itself (because we have no descriptors
         for reading) or when we have received a message */
      if (wait_for_events || message_received != 0) {
         cl_thread_trigger_thread_condition(handle->read_condition, 1);
         cl_thread_trigger_thread_condition(handle->app_condition, 1);

         /* if we have received a message which was no protocol message
            trigger application ( cl_commlib_receive_message() ) */
      }


      /* TODO: never wait for events here, use dummy pipe to wakeup read_select when
               a new connection is added, use select() to sleep */

      if (wait_for_events != 0) {
         if ((ret_val = cl_thread_wait_for_event(thread_config, handle->select_sec_timeout,
                                                 handle->select_usec_timeout)) != CL_RETVAL_OK) {
            switch (ret_val) {
               case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
                  CL_LOG(CL_LOG_INFO, "READ THREAD GOT CONDITION WAIT TIMEOUT");
                  break;
               default:
                  CL_LOG_STR(CL_LOG_INFO, ">got error<: ", cl_get_error_text(ret_val));
                  do_exit = 1;
            }
         }
         /* cleanup all trigger events */
         cl_thread_clear_events(thread_config);
      }
   }

   CL_LOG(CL_LOG_INFO, "exiting ...");

   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}

static int cl_com_handle_ccm_process(cl_com_connection_t *connection) {
   /*
    * ATTENTION:
    * connection list must be locked from calling function
    */
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (connection->connection_state == CL_CONNECTED && connection->connection_sub_state == CL_COM_RECEIVED_CCM) {
      if (cl_raw_list_get_elem_count(connection->send_message_list) == 0 &&
          cl_raw_list_get_elem_count(connection->received_message_list) == 0) {
         CL_LOG(CL_LOG_INFO, "message lists are empty - sending ccrm ...");
         connection->connection_sub_state = CL_COM_SENDING_CCRM;
         return cl_commlib_send_ccrm_message(connection);
      } else {
         CL_LOG(CL_LOG_INFO, "waiting for empty message buffers before sending CCRM message ...");
         CL_LOG_INT(CL_LOG_INFO, "receive buffer:",
                    (int) cl_raw_list_get_elem_count(connection->received_message_list));
         CL_LOG_INT(CL_LOG_INFO, "send buffer   :", (int) cl_raw_list_get_elem_count(connection->send_message_list));
         return CL_RETVAL_LIST_NOT_EMPTY;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/**
 * @brief Main function of the write thread of a handle
 *
 * Flushes the send message queue, polls the connections for writing and writes them. The send message queue and
 * the connection list are locked by scoped guards, each only during its part of a loop round.
 *
 * @param t_conf the cl_thread_settings_t of the thread
 * @return nullptr
 */
static void *cl_com_handle_write_thread(void *t_conf) {
   int return_value = CL_RETVAL_OK;
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   int wait_for_events = 1;
   cl_connection_list_elem_t *elem = nullptr;
   struct timeval now;
   cl_com_handle_t *handle = nullptr;
   int trigger_read_thread = 0;
   char tmp_string[1024];
   cl_app_message_queue_elem_t *mq_elem = nullptr;
   int mq_return_value = CL_RETVAL_OK;
   cl_com_thread_data_t *thread_data = nullptr;
   cl_com_poll_t *poll_handle = nullptr;

   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* get handle from thread_config */
   thread_data = (cl_com_thread_data_t *) thread_config->thread_user_data;
   handle = thread_data->handle;
   poll_handle = thread_data->poll_handle;

   /* thread init */
   if (cl_thread_func_startup(thread_config) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "thread setup error");
      do_exit = 1;
   }

   CL_LOG(CL_LOG_INFO, "starting main loop ...");

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "got no handle pointer! Exit ...");
      do_exit = 1;
   }

   /* ok, thread main */
   while (do_exit == 0) {
      trigger_read_thread = 0;
      cl_thread_func_testcancel(thread_config);

      // a queue that cannot be locked is flushed in a later round
      cl::RawListLock send_queue_lock(handle->send_message_queue);
      while (send_queue_lock.ok() &&
             (mq_elem = cl_app_message_queue_get_first_elem(handle->send_message_queue)) != nullptr) {
         mq_return_value = cl_commlib_append_message_to_connection(handle, mq_elem->snd_destination,
                                                                   mq_elem->snd_ack_type, std::move(mq_elem->snd_data),
                                                                   mq_elem->snd_response_mid, mq_elem->snd_tag,
                                                                   nullptr);
         /* remove queue entries */
         cl_raw_list_remove_elem(handle->send_message_queue, mq_elem->raw_elem);
         if (mq_return_value != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_ERROR, "can't send message:", cl_get_error_text(mq_return_value));
            // a payload that was not taken goes with the element
         }
         cl_com_free_endpoint(&(mq_elem->snd_destination));
         ocs::uti::destroy(mq_elem);
      }
      send_queue_lock.unlock();


      /* do write select */
      ret_val = cl_com_open_connection_request_handler(poll_handle, handle, handle->select_sec_timeout,
                                                       handle->select_usec_timeout, CL_W_SELECT);
      // locked only in the case CL_RETVAL_OK, declared here because a guard cannot be declared in an unbraced case
      cl::RawListLock connection_list_lock(handle->connection_list, false);
      switch (ret_val) {
         case CL_RETVAL_SELECT_TIMEOUT:
            CL_LOG(CL_LOG_INFO, "write select timeout");
            wait_for_events = 0;
            break;
         case CL_RETVAL_SELECT_INTERRUPT:
            CL_LOG(CL_LOG_WARNING, "select interrupt");
            wait_for_events = 0;
            break;
         case CL_RETVAL_NO_SELECT_DESCRIPTORS:
            CL_LOG(CL_LOG_INFO, "no descriptors to select");
            wait_for_events = 1;
            break;
         case CL_RETVAL_OK:
            wait_for_events = 1;
            if (connection_list_lock.lock() != CL_RETVAL_OK) {
               // no connection is written in this round
               CL_LOG_STR(CL_LOG_ERROR, "cannot lock connection list:",
                          cl_get_error_text(connection_list_lock.error()));
            }
            /* read messages */
            elem = connection_list_lock.owns_lock() ? cl_connection_list_get_first_elem(handle->connection_list)
                                                    : nullptr;
            gettimeofday(&now, nullptr);
            while (elem) {
               switch (elem->connection->connection_state) {
                  case CL_OPENING: {
                     /* trigger connect */
                     if (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         elem->connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = cl_com_open_connection(elem->connection, handle->open_connection_timeout, nullptr,
                                                              nullptr);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                              CL_LOG_STR(CL_LOG_ERROR, "could not open connection:", cl_get_error_text(return_value));
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              CL_LOG(CL_LOG_WARNING, "setting connection state to closing");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     } else {
                        /* check timeouts */
                        if (elem->connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->read_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              CL_LOG(CL_LOG_ERROR, "read timeout for connection opening");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (elem->connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->write_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              CL_LOG(CL_LOG_ERROR, "write timeout for connection opening");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_ACCEPTING: {
                     int return_value;
                     if (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         elem->connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = cl_com_connection_complete_accept(elem->connection,
                                                                         handle->open_connection_timeout);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                               return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              CL_LOG_STR(CL_LOG_ERROR, "connection accept error:", cl_get_error_text(return_value));
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        } else {
                           elem->connection->connection_state = CL_CONNECTING;
                           elem->connection->connection_sub_state = CL_COM_READ_INIT;
                           elem->connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                     } else {
                        /* check timeouts */
                        if (elem->connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->read_buffer_timeout_time) {
                              CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (elem->connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->write_buffer_timeout_time) {
                              CL_LOG(CL_LOG_ERROR, "accept timeout for connection");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_CONNECTING: {
                     if (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         elem->connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = cl_com_connection_complete_request(handle->connection_list, elem,
                                                                          handle->open_connection_timeout, CL_W_SELECT);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                               return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              CL_LOG_STR(CL_LOG_ERROR, "connection establish error:", cl_get_error_text(return_value));
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (elem->connection->connection_state == CL_CONNECTED) {
                           cl_commlib_finish_request_completeness(elem->connection);
                           /* connection is now in connect state, do select before next reading */
                           elem->connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }
                     } else {
                        /* check timeouts */
                        if (elem->connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->read_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              CL_LOG(CL_LOG_ERROR, "read timeout for connection completion");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (elem->connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->write_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              CL_LOG(CL_LOG_ERROR, "write timeout for connection completion");
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_CONNECTED: {
                     if (elem->connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         elem->connection->data_write_flag == CL_COM_DATA_READY &&
                         elem->connection->connection_sub_state != CL_COM_DONE) {
                        return_value = cl_commlib_handle_connection_write(elem->connection);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                              CL_LOG_STR(CL_LOG_ERROR, "write to connection: setting close flag! Reason:",
                                         cl_get_error_text(return_value));
                              snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                                       elem->connection->remote->comp_host,
                                       elem->connection->remote->comp_name,
                                       elem->connection->remote->comp_id);
                              cl_commlib_push_application_error(CL_LOG_ERROR, return_value, tmp_string);
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     } else {
                        /* check timeouts */
                        if (elem->connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= elem->connection->write_buffer_timeout_time) {
                              CL_LOG(CL_LOG_ERROR, "write timeout for connected endpoint");
                              snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                                       elem->connection->remote->comp_host,
                                       elem->connection->remote->comp_name,
                                       elem->connection->remote->comp_id);
                              cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SEND_TIMEOUT, tmp_string);
                              elem->connection->connection_state = CL_CLOSING;
                              elem->connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }
                  default: {
                     break;
                  }
               } /* end of switch */

               cl_com_handle_ccm_process(elem->connection);

               if (elem->connection->connection_sub_state == CL_COM_DONE) {
                  /* wake up read thread when a connection should be removed */
                  trigger_read_thread = 1;
               }
               if (elem->connection->data_write_flag == CL_COM_DATA_READY) {
                  /* still data to write, do not wait for events */
                  wait_for_events = 0;
               }
               elem = cl_connection_list_get_next_elem(elem);
            }

            /* now take list entry and add it at least if there are more connections */
            /* this must be done in order to NOT prefer the first connection in list */
            if (connection_list_lock.owns_lock() && cl_raw_list_get_elem_count(handle->connection_list) > 1) {
               elem = cl_connection_list_get_first_elem(handle->connection_list);
               cl_raw_list_dechain_elem(handle->connection_list, elem->raw_elem);
               cl_raw_list_append_dechained_elem(handle->connection_list, elem->raw_elem);
            }

            connection_list_lock.unlock();
            if (trigger_read_thread != 0) {
               cl_thread_trigger_event(handle->read_thread);
            }
            break;
         default:
            wait_for_events = 1;
            CL_LOG_STR(CL_LOG_ERROR, "got error:", cl_get_error_text(ret_val));
            break;
      }  /* switch */
      /* look for write_ready external file descriptors and call their callback functions */
      cl_com_trigger_external_fds(handle, CL_W_SELECT);

      if (wait_for_events != 0) {
         if ((ret_val = cl_thread_wait_for_event(thread_config, handle->select_sec_timeout,
                                                 handle->select_usec_timeout)) != CL_RETVAL_OK) {
            switch (ret_val) {
               case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
                  CL_LOG(CL_LOG_INFO, "WRITE THREAD GOT CONDITION WAIT TIMEOUT");
                  break;
               default:
                  CL_LOG_STR(CL_LOG_INFO, ">got error<: ", cl_get_error_text(ret_val));
                  do_exit = 1;
            }
         }
         /* set event count to zero, because this thread will
            not wait when something is to do */
         cl_thread_clear_events(thread_config);
      }
   }
   CL_LOG(CL_LOG_INFO, "exiting ...");

   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}

/* MT-NOTE: getuniquehostname() is MT safe */
/** @brief Resolve a host name to the canonical name the cluster uses
 * @param hostin the name to resolve
 * @param hostout receives the canonical name
 * @param refresh_aliases re-read the alias file first
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int getuniquehostname(const char *hostin, char *hostout, int refresh_aliases) {
   char *resolved_host = nullptr;
   int ret_val;

   if (refresh_aliases != 0) {
      /* TODO: refresh host alias file? But it's never used */
      CL_LOG(CL_LOG_ERROR, "getuniquehostname() refresh of alias file not implemented");
   }
   ret_val = cl_com_cached_gethostbyname((char *) hostin, &resolved_host, nullptr, nullptr, nullptr);
   if (resolved_host != nullptr) {
      if (strlen(resolved_host) >= CL_MAXHOSTNAMELEN) {
         char tmp_buffer[1024];
         snprintf(tmp_buffer, 1024, MSG_CL_COMMLIB_HOSTNAME_EXEEDS_MAX_HOSTNAME_LENGTH_SU,
                  resolved_host, static_cast<uint32_t>(CL_MAXHOSTNAMELEN - 1));
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_HOSTNAME_LENGTH_ERROR, tmp_buffer);
         sge_free(&resolved_host);
         return CL_RETVAL_HOSTNAME_LENGTH_ERROR;
      }
      snprintf(hostout, CL_MAXHOSTNAMELEN, "%s", resolved_host);
      sge_free(&resolved_host);
   }
   return ret_val;
}

/**
 * @brief Remove received messages the application did not fetch within the message timeout
 *
 * Runs at most once a minute. The messages ready mutex, the received message queue and the received message
 * list of each connection are held by scoped guards (lock order: mutex, queue, list) while the messages are
 * removed.
 *
 * @param handle the handle
 */
static void cl_commlib_app_message_queue_cleanup(cl_com_handle_t *handle) {
   struct timeval now;

   /*
      do some connection cleanup
      - remove received messages not fetched by application
    */
   if (handle != nullptr) {
      gettimeofday(&now, nullptr);
      if (now.tv_sec < handle->last_message_queue_cleanup_time.tv_sec) {
         /* system clock was modified */
         handle->last_message_queue_cleanup_time.tv_sec = 0;
      }
      if (now.tv_sec - handle->last_message_queue_cleanup_time.tv_sec < 60) {
         CL_LOG(CL_LOG_DEBUG, "skipping application message queue update - time not reached");
         return;
      }
      handle->last_message_queue_cleanup_time.tv_sec = now.tv_sec;
      handle->last_message_queue_cleanup_time.tv_usec = now.tv_usec;

      CL_LOG(CL_LOG_INFO, "checking application message queue for out-timed messages ...");

      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
      if (handle->messages_ready_for_read != 0) {
         cl_app_message_queue_elem_t *app_mq_elem = nullptr;
         struct timeval now;
         long timeout_time = 0;
         cl_com_connection_t *connection = nullptr;

         /* compute timeout */
         gettimeofday(&now, nullptr);

         cl::RawListLock received_queue_lock(handle->received_message_queue);
         if (!received_queue_lock.ok()) {
            // the timed out messages are removed in a later round
            CL_LOG_STR(CL_LOG_ERROR, "cannot lock received message queue:",
                       cl_get_error_text(received_queue_lock.error()));
            return;
         }
         app_mq_elem = cl_app_message_queue_get_first_elem(handle->received_message_queue);
         while (app_mq_elem) {
            cl_message_list_elem_t *message_elem = nullptr;
            cl_message_list_elem_t *next_message_elem = nullptr;

            connection = app_mq_elem->rcv_connection;
            app_mq_elem = cl_app_message_queue_get_next_elem(app_mq_elem);

            cl::RawListLock received_list_lock(connection->received_message_list);
            if (!received_list_lock.ok()) {
               // the timed out messages of this connection are removed in a later round
               CL_LOG_STR(CL_LOG_ERROR, "cannot lock received message list:",
                          cl_get_error_text(received_list_lock.error()));
               continue;
            }
            next_message_elem = cl_message_list_get_first_elem(connection->received_message_list);
            while (next_message_elem) {
               cl_com_message_t *message = nullptr;
               message_elem = next_message_elem;
               next_message_elem = cl_message_list_get_next_elem(message_elem);
               message = message_elem->message;
               if (message != nullptr && message->message_state == CL_MS_READY) {
                  timeout_time = message->message_receive_time.tv_sec + handle->message_timeout;
                  if (timeout_time <= now.tv_sec) {
                     CL_LOG(CL_LOG_WARNING, "removing message because of message_timeout");

                     cl_message_list_remove_receive(connection, message, 0);
                     handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                     cl_app_message_queue_remove(handle->received_message_queue, connection, 0, false);
                     cl_com_free_message(&message);
                  }
               }
            }
         }
      }
   }
}

/**
 * @brief Returns the number of messages in the
 *
 * Returns the number of messages in the send queue of the commlib
 * library, i.e. the messages that were placed into the send queue
 * using the cl_commlib_send_message() function but were not
 * immediately sent.
 *
 * The connection list and the send message list of the first connection are locked by scoped guards while the
 * messages are counted.
 *
 * @param handle Handle of the commlib instance.
 *
 * @return Number of messages in send queue.
 *
 * @note MT-NOTE: cl_com_messages_in_send_queue() is MT safe
 *       @todo It only returns the number of messages in the *first* connection.
 *       What if we have multiple connections?
 */
unsigned long cl_com_messages_in_send_queue(cl_com_handle_t *handle) {
   cl_connection_list_elem_t *con_elem = nullptr;
   unsigned long elems = 0;

   if (handle != nullptr) {
      if (handle->connection_list != nullptr) {
         // a list that cannot be locked counts as empty
         cl::RawListLock connection_list_lock(handle->connection_list);
         con_elem = connection_list_lock.ok() ? cl_connection_list_get_first_elem(handle->connection_list) : nullptr;

         if (con_elem != nullptr) {
            cl::RawListLock send_list_lock(con_elem->connection->send_message_list);
            elems = send_list_lock.ok() ? cl_raw_list_get_elem_count(con_elem->connection->send_message_list) : 0;
         }
      }
   }
   return elems;
}

