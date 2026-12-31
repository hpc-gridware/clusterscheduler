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

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <strings.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <cerrno>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_hostname.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_signal.h"
#include "uti/sge_log.h"
#include "uti/sge_time.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_or_null.h"
#include "uti/ocs_string_format.h"

#include "comm/cl_commlib.h"
#include "comm/ocs_HandleList.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_ConnectionPoll.h"
#include "comm/ocs_AppMessageQueue.h"
#include "comm/ocs_MessageList.h"
#include "comm/ocs_HostList.h"
#include "comm/ocs_EndpointList.h"
#include "comm/ocs_ApplicationErrorList.h"
#include "comm/ocs_FdList.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_AckMessage.h"
#include "comm/ocs_CloseMessage.h"
#include "comm/ocs_StatusMessage.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_Message.h"
#include "comm/lists/ocs_ParameterList.h"

#include "comm/msg_commlib.h"
#include "comm/lists/ocs_ThreadList.h"
#include "comm/lists/ocs_StringList.h"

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

static void cl_thread_read_write_thread_cleanup_function(ocs::comm::Thread *thread_config);

static int cl_commlib_delete_handle_threads(cl_com_handle_t *handle);

static void cl_commlib_trigger_thread_event(ocs::comm::Thread *thread);

static void cl_com_default_application_debug_client_callback(int dc_connected, int debug_level);

static int cl_commlib_check_callback_functions();

static int cl_commlib_check_connection_count(cl_com_handle_t *handle);

static int cl_commlib_calculate_statistic(cl_com_handle_t *handle, bool force_update,
                                          const ocs::comm::ConnectionList::Lock *held_lock);

static int cl_commlib_handle_debug_clients(cl_com_handle_t *handle);

static int cl_commlib_handle_connection_read(ocs::comm::Connection *connection,
                                             const ocs::comm::ConnectionList::Lock &connection_list_lock);

static int cl_commlib_handle_connection_write(ocs::comm::Connection *connection);

static int cl_commlib_finish_request_completeness(ocs::comm::Connection *connection);

static int cl_commlib_handle_connection_ack_timeouts(ocs::comm::Connection *connection);

static int cl_com_trigger(cl_com_handle_t *handle, int synchron);

/* threads functions */
static void *cl_com_trigger_thread(void *t_conf);

static void *cl_com_handle_service_thread(void *t_conf);

static void *cl_com_handle_write_thread(void *t_conf);

static void *cl_com_handle_read_thread(void *t_conf);

static int cl_com_handle_ccm_process(ocs::comm::Connection *connection);

static int cl_commlib_append_message_to_connection(cl_com_handle_t *handle,
                                                   const char *comp_host,
                                                   const char *comp_name,
                                                   unsigned long comp_id,
                                                   const struct in_addr &addr,
                                                   cl_xml_ack_type_t ack_type,
                                                   ocs::ByteBuffer &&payload,
                                                   unsigned long response_mid,
                                                   unsigned long tag,
                                                   unsigned long *mid,
                                                   bool ack_awaited,
                                                   uint64_t *connection_serial = nullptr);

/* global lists */

/* cl_com_handle_list
 * ==================
 *
 * Each entry in this list is a service handler connection */
static pthread_mutex_t cl_com_handle_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static ocs::comm::HandleList *cl_com_handle_list = nullptr;


/* cl_com_setup_done
 * =================
 *
 * Set by cl_com_setup_commlib() and reset by cl_com_cleanup_commlib(), guarded by cl_com_setup_mutex; the mutex
 * also guards setting cl_commlib_debug_resolvable_hosts and cl_commlib_debug_unresolvable_hosts. Until CS-3534
 * the commlib log list stood for it.
 */
static pthread_mutex_t cl_com_setup_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool cl_com_setup_done = false;
// SGE_COMMLIB_DEBUG_RESOLVE and SGE_COMMLIB_DEBUG_NO_RESOLVE: set by the first cl_com_setup_commlib() that finds
// them and never changed or freed afterwards, so a thread resolving a host name while another one cleans the commlib
// up never reads freed memory
static std::string cl_commlib_debug_resolvable_hosts;
static std::string cl_commlib_debug_unresolvable_hosts;

/* SGE_ADDRESS_FROM_HOSTNAME overrides what the bootstrap file asked for. It exists so
   the conversion can be exercised by a client that never reads a bootstrap file. */
// Set once by cl_com_setup_commlib() and cleared by cl_com_cleanup_commlib(); empty when the variable is not set
static std::string cl_commlib_env_address_from_hostname;

/* cl_com_host_list
 * ================
 *
 * Each entry in this list is a cached cl_get_hostbyname()
   or cl_gethostbyaddr() call. Shared: cl_com_cleanup_commlib() only drops the global reference, a thread that
   got the list from cl_com_get_host_list() keeps it alive until it is done with it (CS-3426). */
static pthread_mutex_t cl_com_host_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::shared_ptr<ocs::comm::HostList> cl_com_host_list;

/* cl_com_endpoint_list
 * ====================
 *
 * Each entry in this list is a known endpoint */
static pthread_mutex_t cl_com_endpoint_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static ocs::comm::EndpointList *cl_com_endpoint_list = nullptr;

/* cl_com_thread_list
 * ================
 *
 * Each entry is an ocs::comm::Thread
 */
static pthread_mutex_t cl_com_thread_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static ocs::comm::ThreadList *cl_com_thread_list = nullptr;

/* cl_com_application_error_list
 * =============================
 *
 * Each entry is an error which has to provided to the application
 *
 */
// the pointer is set and read under cl_com_error_mutex, the list has its own mutex for its entries
static ocs::comm::ApplicationErrorList *cl_com_application_error_list = nullptr;

/* cl_com_parameter_list
 * =========================
 *
 * Each entry in this list is a parameter out of the qmaster params. The mutex guards the pointer and the list,
 * which has no lock of its own; the list exists between cl_com_setup_commlib() and cl_com_cleanup_commlib(). */
static pthread_mutex_t cl_com_parameter_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static ocs::comm::ParameterList *cl_com_parameter_list = nullptr;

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

/* global application function pointer deciding about connecting endpoints, see cl_com_set_admission_func() */
static std::atomic<cl_app_admission_func_t> cl_com_application_admission_func{nullptr};

/* global application function pointer for errors */
// also guards the pointer cl_com_application_error_list
static pthread_mutex_t cl_com_error_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_error_func_t cl_com_error_status_func = nullptr;

/* global application function pointer for getting tag id names */
static pthread_mutex_t cl_com_tag_name_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_tag_name_func_t cl_com_tag_name_func = nullptr;

static pthread_mutex_t cl_com_ssl_setup_mutex = PTHREAD_MUTEX_INITIALIZER;
/// The SSL setup of the process; never destroyed, so that a commlib thread still reading it while the process
/// exits does not find it freed (as before it became a Ptr, cf. CS-3468)
static ocs::comm::SslSetup::Ptr &cl_com_ssl_setup_config = *new ocs::comm::SslSetup::Ptr();

/// Set by cl_com_ignore_timeouts() from signal handlers and other threads, read by the commlib threads
/// (CS-3761): a lock-free atomic is both async-signal-safe and free of data races.
static std::atomic<bool> cl_ingore_timeout{false};
static_assert(std::atomic<bool>::is_always_lock_free, "the ignore-timeouts flag is written from signal handlers");


/* this is the offical commlib boolean parameter setup
   TODO: merge all global settings into this structure */
/** @brief The commlib's process wide settings
 *
 * @todo All global settings should be merged into this structure; most still
 *       live in file scope variables beside it.
 */
struct cl_com_global_settings_t {
   bool delayed_listen;   ///< Do not accept connections until the application says it is ready
   bool trust_client_hostname; ///< Accept the host name a client announces, without checking it against its address

   /** Format the address of a client is derived from, instead of resolving its host
       name; empty while names are resolved as usual */
   std::string address_from_hostname;
};

/** @brief What the read and write threads are handed at startup */
struct cl_com_thread_data_t {
   cl_com_handle_t *handle{};                  ///< The handle the thread works for, not owned
   ocs::comm::ConnectionPoll connection_poll;  ///< The `poll()` arrays of the thread
};

static pthread_mutex_t cl_com_global_settings_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_com_global_settings_t cl_com_global_settings = {false, false, {}};

static void cl_message_list_append_send(ocs::comm::Connection *connection,
                                        const ocs::comm::MessageList::Lock &send_list_lock,
                                        cl_com_message_t *message);

static int cl_message_list_remove_send(ocs::comm::Connection *connection,
                                       const ocs::comm::MessageList::Lock &send_list_lock,
                                       cl_com_message_t *message);

static void cl_message_list_append_send_locking(ocs::comm::Connection *connection, cl_com_message_t *message);

static void cl_message_list_append_receive(ocs::comm::Connection *connection,
                                           const ocs::comm::MessageList::Lock &received_list_lock,
                                           cl_com_message_t *message);

static int cl_message_list_remove_receive(ocs::comm::Connection *connection,
                                          const ocs::comm::MessageList::Lock &received_list_lock,
                                          cl_com_message_t *message);

/*
 * Prevent these functions made inline by compiler. This is
 * necessary for Solaris 10 dtrace pid provider to work.
 */
#ifdef SOLARIS
#pragma no_inline(cl_message_list_append_send, cl_message_list_remove_send, cl_message_list_append_receive, cl_message_list_remove_receive)
#endif

/** @brief Add a message to the received message list of its connection
 *
 * Kept as a function of its own for the dtrace probes in `source/scripts/dtrace/monitor.d`.
 *
 * @param connection the connection
 * @param received_list_lock the token of the connection's received message list lock
 * @param message the message, not nullptr; the list does not take it over
 * @return nothing
 * @throw std::bad_alloc if no list node can be had
 */
static void cl_message_list_append_receive(ocs::comm::Connection *connection,
                                           const ocs::comm::MessageList::Lock &received_list_lock,
                                           cl_com_message_t *message) {
   connection->received_message_list->append(received_list_lock, message);
}

/** @brief Take a message out of the received message list of its connection
 *
 * Kept as a function of its own for the dtrace probes in `source/scripts/dtrace/monitor.d`.
 *
 * @param connection the connection
 * @param received_list_lock the token of the connection's received message list lock
 * @param message the message
 * @return #CL_RETVAL_OK, or #CL_RETVAL_CONNECTION_NOT_FOUND if the message is not in the list
 */
static int cl_message_list_remove_receive(ocs::comm::Connection *connection,
                                          const ocs::comm::MessageList::Lock &received_list_lock,
                                          cl_com_message_t *message) {
   return connection->received_message_list->remove(received_list_lock, message) ? CL_RETVAL_OK
                                                                                 : CL_RETVAL_CONNECTION_NOT_FOUND;
}

/** @brief Add a message to the send message list of its connection
 *
 * Kept as a function of its own for the dtrace probes in `source/scripts/dtrace/monitor.d`.
 *
 * @param connection the connection
 * @param send_list_lock the token of the connection's send message list lock
 * @param message the message, not nullptr; the list does not take it over
 * @return nothing
 * @throw std::bad_alloc if no list node can be had
 */
static void cl_message_list_append_send(ocs::comm::Connection *connection,
                                        const ocs::comm::MessageList::Lock &send_list_lock,
                                        cl_com_message_t *message) {
   connection->send_message_list->append(send_list_lock, message);
}

/** @brief Add a message to the send message list of its connection, under a lock of its own
 * @param connection the connection
 * @param message the message, not nullptr; the list does not take it over
 * @return nothing
 * @throw std::bad_alloc if no list node can be had
 */
static void cl_message_list_append_send_locking(ocs::comm::Connection *connection, cl_com_message_t *message) {
   const ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
   cl_message_list_append_send(connection, send_list_lock, message);
}

/** @brief Take a message out of the send message list of its connection
 *
 * Kept as a function of its own for the dtrace probes in `source/scripts/dtrace/monitor.d`.
 *
 * @param connection the connection
 * @param send_list_lock the token of the connection's send message list lock
 * @param message the message
 * @return #CL_RETVAL_OK, or #CL_RETVAL_CONNECTION_NOT_FOUND if the message is not in the list
 */
static int cl_message_list_remove_send(ocs::comm::Connection *connection,
                                       const ocs::comm::MessageList::Lock &send_list_lock,
                                       cl_com_message_t *message) {
   return connection->send_message_list->remove(send_list_lock, message) ? CL_RETVAL_OK
                                                                         : CL_RETVAL_CONNECTION_NOT_FOUND;
}

/** @brief Find the sent message a SIRM or an ACK answers
 * @param connection the connection
 * @param send_list_lock the token of the connection's send message list lock
 * @param mid the id of the sent message
 * @return the message waiting for its answer (state #CL_MS_PROTOCOL) with that id, or nullptr
 */
static cl_com_message_t *ocs_commlib_find_sent_message(ocs::comm::Connection *connection,
                                                       const ocs::comm::MessageList::Lock &send_list_lock,
                                                       unsigned long mid) {
   for (cl_com_message_t *sent : connection->send_message_list->messages(send_list_lock)) {
      if (sent->message_state == CL_MS_PROTOCOL && sent->message_id == mid) {
         return sent;
      }
   }
   return nullptr;
}

/** @brief Find the next message of a connection that still has to be written
 * @param messages the send message list of the connection
 * @param from where to start looking
 * @return the first message from @p from on that is neither waiting for an answer nor sent, or `messages.end()`
 */
static ocs::comm::MessageList::Messages::const_iterator
ocs_commlib_find_unsent(const ocs::comm::MessageList::Messages &messages,
                        ocs::comm::MessageList::Messages::const_iterator from) {
   return std::find_if(from, messages.end(), [](const cl_com_message_t *message) {
      return message->message_state != CL_MS_PROTOCOL && message->message_state != CL_MS_READY;
   });
}

/** @brief The MIH a message is sent with
 * @param message the message to be sent
 * @return the header with the id, payload length, data format, acknowledge type, tag and response id of @p message
 */
static ocs::comm::MessageInfoHeader
ocs_commlib_mih_of(const cl_com_message_t *message) {
   ocs::comm::MessageInfoHeader mih;
   mih.mid = message->message_id;
   mih.dl = message->message_length;
   mih.df = message->message_df;
   mih.mat = message->message_mat;
   mih.tag = message->message_tag;
   mih.rid = message->message_response_id;
   return mih;
}

/** @brief The host name cache
 *
 * The caller shares the ownership of the cache: it stays valid as long as the returned pointer is held, also when
 * cl_com_cleanup_commlib() runs meanwhile (CS-3426). Hold it only for the work at hand, not across calls.
 *
 * @return the cache, or an empty pointer before setup and after cleanup
 */
std::shared_ptr<ocs::comm::HostList> cl_com_get_host_list() {
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   return cl_com_host_list;
}

/** @brief The endpoints the commlib knows about
 * @return the list, or nullptr before setup
 */
ocs::comm::EndpointList *cl_com_get_endpoint_list() {
   ocs::comm::EndpointList *endpoint_list = nullptr;
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   endpoint_list = cl_com_endpoint_list;
   return endpoint_list;
}

/** @brief Register the hook that decides whether a connecting endpoint is admitted
 *
 * The hook is asked once per incoming connection, when its connect message has been read and before the
 * connect response is sent. It runs in a commlib thread with the connection list of the handle locked, so it
 * must be cheap and must not call back into the commlib. A refused endpoint gets a connect response
 * "service not ready" carrying the text of the hook, which its commlib reports as #CL_RETVAL_SERVICE_NOT_READY:
 * the refusal is meant to be transient, the client may send its request again later. qmaster uses it to refuse
 * clients while it is still reading its spooled data (CS-3522).
 *
 * The hook can be registered before the commlib is set up and before any handle exists.
 *
 * @param admission_func the hook, or nullptr to admit every endpoint again
 * @return #CL_RETVAL_OK
 */
int cl_com_set_admission_func(cl_app_admission_func_t admission_func) {
   cl_com_application_admission_func.store(admission_func, std::memory_order_release);
   return CL_RETVAL_OK;
}

/** @brief The hook registered with cl_com_set_admission_func()
 * @return the hook, or nullptr when every endpoint is admitted
 */
cl_app_admission_func_t cl_com_get_admission_func() {
   return cl_com_application_admission_func.load(std::memory_order_acquire);
}

/** @brief Did the service refuse exactly this connection of the handle with "service not ready"? (CS-3522)
 *
 * A sender learns the serial of the connection its message was queued on from cl_commlib_send_message() or
 * cl_commlib_get_endpoint_status() and asks here after a failure. A true answer proves the message was never
 * transmitted: the service decides at the connect response only and never refuses an endpoint it admitted, and a
 * message is written only once the connection is connected. The refusal is recorded before the connection and the
 * messages queued on it are removed, so a send or receive failing because of it finds it recorded already.
 *
 * Refusals of other connections of the handle, also those of other threads sharing it, are not reported: they say
 * nothing about this message. A serial the handle does not remember, 0 included, reads as not refused.
 *
 * @param handle the handle the message was sent through, may be nullptr
 * @param connection_serial the serial of the connection the message was queued on, 0 when unknown
 * @param[out] reason receives the reason the service gave with the refusal, may be nullptr
 * @return true when exactly this connection was refused; false for a nullptr handle and an unknown serial
 *
 * @note MT-NOTE: cl_com_connection_refused_not_ready() is MT safe
 */
bool cl_com_connection_refused_not_ready(const cl_com_handle_t *handle, const uint64_t connection_serial,
                                         std::string *reason) {
   if (handle == nullptr) {
      return false;
   }
   return handle->refused_not_ready.was_refused(connection_serial, reason);
}

/** @brief Register the hook answering a SIM, i.e. `qping -info`
 * @param status_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_status_func(cl_app_status_func_t status_func) {
   DENTER(COMMD_LAYER);
   ocs::uti::ScopedMutex application_mutex_lock("cl_com_application_mutex", &cl_com_application_mutex);
   cl_com_application_status_func = status_func;
   DRETURN(CL_RETVAL_OK);
}

/** @brief Read one commlib parameter
 * @param parameter the name
 * @param value receives a copy of the value; left untouched when the name is not set or on an error
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_UNKNOWN_PARAMETER for a name that is not set,
 *         #CL_RETVAL_PARAMS for a bad argument or before cl_com_setup_commlib()
 */
int cl_com_get_parameter_list_value(const char *parameter, std::string *value) {
   DENTER(COMMD_LAYER);
   if (parameter == nullptr || value == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }
   std::optional<std::string> found = cl_com_parameter_list->get(parameter);
   if (!found) {
      DRETURN(CL_RETVAL_UNKNOWN_PARAMETER);
   }
   *value = std::move(*found);
   DRETURN(CL_RETVAL_OK);
}

/** @brief All parameters as one `name=value:name=value` string
 * @param param_string receives the string in the order the names were first set, the empty string if no
 *                     parameter is set; left untouched on an error
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a bad argument or before cl_com_setup_commlib()
 */
int cl_com_get_parameter_list_string(std::string *param_string) {
   if (param_string == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   *param_string = cl_com_parameter_list->to_string();
   return CL_RETVAL_OK;
}

/** @brief Set one commlib parameter; the value of a name that is set already is replaced
 * @param parameter the name
 * @param value the value
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a bad argument or before cl_com_setup_commlib()
 */
int cl_com_set_parameter_list_value(const char *parameter, const char *value) {
   if (parameter == nullptr || value == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   const bool appended = cl_com_parameter_list->set(parameter, value);
   // written without the list mutex, so that a debug message hook does not run under it
   parameter_list_mutex_lock.unlock();
   if (appended) {
      DPRINTF_LAYER(COMMD_LAYER, "adding new parameter: %s", ocs::uti::or_null(parameter));
      DPRINTF_LAYER(COMMD_LAYER, "value is            : %s", ocs::uti::or_null(value));
   }
   return CL_RETVAL_OK;
}

/** @brief Forget one commlib parameter
 * @param parameter the name
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_UNKNOWN_PARAMETER for a name that is not set,
 *         #CL_RETVAL_PARAMS for a bad argument or before cl_com_setup_commlib()
 */
int cl_com_remove_parameter_list_value(const char *parameter) {
   if (parameter == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return cl_com_parameter_list->remove(parameter) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN_PARAMETER;
}

/** @brief Apply a whole `name=value,...` parameter string at once
 *
 * Resets `gdi_timeout`, `gdi_retries` and `cl_ping` to their defaults, then takes the values of those three from
 * the string, whose entries are separated by `,`, `;` or blanks. Other entries are ignored, as are values that are
 * not a number (`gdi_timeout`, `gdi_retries`) or not `true`/`false` (`cl_ping`).
 *
 * @param parameter the string, e.g. qmaster_params; nullptr only resets the defaults
 * @return #CL_RETVAL_OK
 */
int cl_com_update_parameter_list(const char *parameter) {
   DENTER(COMMD_LAYER);
   cl_com_set_parameter_list_value("gdi_timeout", "60");
   cl_com_set_parameter_list_value("gdi_retries", "0");
   cl_com_set_parameter_list_value("cl_ping", "false");

   // overriding the default values with values found in qmaster_params
   for (const std::string_view param_token : ocs::uti::Tokens(parameter, ",; ")) {
      if (param_token.find("gdi_timeout") == std::string_view::npos &&
          param_token.find("gdi_retries") == std::string_view::npos &&
          param_token.find("cl_ping") == std::string_view::npos) {
         continue;
      }
      ocs::uti::Tokenizer sub_tokens{param_token, "="};
      const std::optional<std::string> name = sub_tokens.next_string();
      const std::optional<std::string> value = sub_tokens.next_string();
      if (!name || !value) {
         continue;
      }
      if (name->find("gdi_timeout") != std::string::npos || name->find("gdi_retries") != std::string::npos) {
         if (sge_str_is_number(value->c_str())) {
            cl_com_set_parameter_list_value(name->c_str(), value->c_str());
         }
      } else if (name->find("cl_ping") != std::string::npos) {
         if (strcasecmp(value->c_str(), "true") == 0 || strcasecmp(value->c_str(), "false") == 0) {
            cl_com_set_parameter_list_value(name->c_str(), value->c_str());
         }
      }
   }
   DRETURN(CL_RETVAL_OK);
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
   DENTER(COMMD_LAYER);
   ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   cl_com_error_status_func = error_func;
   DRETURN(CL_RETVAL_OK);
}

/** @brief Register the hook naming message tags for debug clients
 * @param tag_name_func the hook, or nullptr to unregister
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_tag_name_func(cl_tag_name_func_t tag_name_func) {
   DENTER(COMMD_LAYER);
   ocs::uti::ScopedMutex tag_name_mutex_lock("cl_com_tag_name_mutex", &cl_com_tag_name_mutex);
   cl_com_tag_name_func = *tag_name_func;
   DRETURN(CL_RETVAL_OK);
}

/** @brief Copy the registered hooks onto a new connection
 * @param connection the connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_callback_functions(ocs::comm::Connection *connection) {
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
 * @return #CL_RETVAL_OK when the error was queued, also before cl_com_setup_commlib(), when it is dropped;
 *         #CL_RETVAL_PARAMS for a nullptr text, the error is queued with a placeholder text then;
 *         #CL_RETVAL_UNKNOWN when no error function is set, the error is dropped then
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
      DPRINTF_LAYER(COMMD_LAYER, "add application error id: %s", ocs::comm::error_text(cl_error));
      DPRINTF_LAYER(COMMD_LAYER, "add application error: %s", ocs::uti::or_null(cl_info));
      struct timeval now{};
      gettimeofday(&now, nullptr);
      // before cl_com_setup_commlib() there is no list, the error is dropped as before
      if (cl_com_application_error_list != nullptr &&
          cl_com_application_error_list->push(cl_err_type, cl_error, cl_info, now)) {
         // reported within the last CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT seconds: queued as already logged
         DPRINTF_LAYER(COMMD_LAYER, "ignore application error - found entry in already logged list: %s",
                       ocs::comm::error_text(cl_error));
         DPRINTF_LAYER(COMMD_LAYER, "ignore application error - found entry in already logged list: %s",
                       ocs::uti::or_null(cl_info));
      }
   } else {
      retval = CL_RETVAL_UNKNOWN;
      DPRINTF_LAYER(COMMD_LAYER, "no application error function set");
      DPRINTF_LAYER(COMMD_LAYER, "ignore application error id: %s", ocs::comm::error_text(cl_error));
      DPRINTF_LAYER(COMMD_LAYER, "ignore application error: %s", ocs::uti::or_null(cl_info));
   }
   return retval;
}

/**
 * @brief Hand the queued application errors to the application's error function
 *
 * Only called in the application's context (not by a commlib thread). The queued errors are taken out of the list
 * at once; cl_com_error_mutex is held while they are handed over, so the error function is called for one batch at
 * a time and in the order the errors were queued, without the list lock.
 *
 * @return CL_RETVAL_OK, or CL_RETVAL_PARAMS before cl_com_setup_commlib(); nothing is handed over then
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
   ocs::comm::Thread *actual_thread = nullptr;
   bool is_commlib_thread = false;

   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         break;
      default:
         actual_thread = ocs::comm::Thread::current();
         if (actual_thread != nullptr) {
            if (actual_thread->type() == ocs::comm::ThreadType::COMMLIB) {
               DPRINTF_LAYER(COMMD_LAYER, "called by commlib internal thread");
               is_commlib_thread = true;
            }
         }
         break;
   }

   /* check if caller is application (thread) */
   if (!is_commlib_thread) {
      DPRINTF_LAYER(COMMD_LAYER, "called by commlib external thread");

      /* here we are in application context, we can call trigger functions */
      ocs::uti::ScopedMutex error_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
      if (cl_com_application_error_list == nullptr) {
         // nothing to hand over before cl_com_setup_commlib()
         return CL_RETVAL_PARAMS;
      }
      for (const cl_application_error_list_elem_t &error : cl_com_application_error_list->take_all()) {
         /* now trigger application error func */
         if (cl_com_error_status_func != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "triggering application error function");
            cl_com_error_status_func(&error);
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "can't trigger application error function: no function set");
         }
      }
   }
   return CL_RETVAL_OK;
}


/**
 * @brief Check whether the commlib is set up
 *
 * @return true after cl_com_setup_commlib() and before cl_com_cleanup_commlib(), else false
 *
 * @note MT-NOTE: cl_com_setup_commlib_complete() is MT safe
 *
 * @see #cl_com_setup_commlib
 */
bool cl_com_setup_commlib_complete() {
   DENTER(COMMD_LAYER);
   ocs::uti::ScopedMutex setup_mutex_lock("cl_com_setup_mutex", &cl_com_setup_mutex);
   DRETURN(cl_com_setup_done);
}

/** @brief The host names that resolve to themselves without a lookup, from SGE_COMMLIB_DEBUG_RESOLVE
 *
 * Needs no mutex: the value is set by the first cl_com_setup_commlib() that finds the variable, before any
 * thread of the commlib resolves a name, and is not changed or freed until the process exits.
 *
 * @return the names, separated by blanks or commas; empty if the variable was not set. The commlib owns it.
 */
const std::string &cl_com_get_resolvable_hosts() {
   return cl_commlib_debug_resolvable_hosts;
}

/** @brief The host names that fail to resolve without a lookup, from SGE_COMMLIB_DEBUG_NO_RESOLVE
 *
 * Needs no mutex, see cl_com_get_resolvable_hosts().
 *
 * @return the names, separated by blanks or commas; empty if the variable was not set. The commlib owns it.
 */
const std::string &cl_com_get_unresolvable_hosts() {
   return cl_commlib_debug_unresolvable_hosts;
}

/** @brief Is this descriptor usable?
 * @param fd the descriptor
 * @return true when it is open and below the process limit
 */
bool cl_com_is_valid_fd(int fd) {

   if (fd < 0) {
      DPRINTF_LAYER(COMMD_LAYER, "filedescriptor is < 0: %d", fd);
      return false;
   }

   return true;
}

/** @brief Switch on the debug messages of the commlib
 *
 * Turns on #INFOPRINT for the two layers of the commlib, #COMMD_LAYER and #COMMT_LAYER, in the debug trace of
 * libuti; the messages go where the trace goes, by default to stderr. The same as the letters `h` and `n` with
 * class `i` in `SGE_DEBUG_LEVEL`.
 *
 * @note MT-NOTE: ocs_comm_enable_debug_messages() is not MT safe, it is meant for the start of a program
 */
void ocs_comm_enable_debug_messages() {
   DENTER(COMMD_LAYER);
   rmon_enable_layer(COMMD_LAYER, INFOPRINT);
   rmon_enable_layer(COMMT_LAYER, INFOPRINT);
}

/** @brief Start the commlib, once per process
 *
 * The commlib writes its debug messages into the debug trace of libuti on #COMMD_LAYER and #COMMT_LAYER
 * (CS-3534). For a transition period a value above 0 in the environment variable `SGE_COMMLIB_DEBUG` switches
 * them on, see ocs_comm_enable_debug_messages(); its former levels are no longer told apart.
 *
 * @param t_mode whether the commlib runs threads of its own
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_commlib(cl_thread_mode_t t_mode) {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_OK;
   ocs::comm::Thread *thread_p = nullptr;
   bool duplicate_call = false;
   bool different_thread_mode = false;
   char *help = nullptr;

   ocs::uti::ScopedMutex setup_mutex_lock("cl_com_setup_mutex", &cl_com_setup_mutex);
   // set once, see cl_com_get_resolvable_hosts()
   help = getenv("SGE_COMMLIB_DEBUG_RESOLVE");
   if (help != nullptr && cl_commlib_debug_resolvable_hosts.empty()) {
      cl_commlib_debug_resolvable_hosts = help;
   }
   help = getenv("SGE_COMMLIB_DEBUG_NO_RESOLVE");
   if (help != nullptr && cl_commlib_debug_unresolvable_hosts.empty()) {
      cl_commlib_debug_unresolvable_hosts = help;
   }
   help = getenv("SGE_ADDRESS_FROM_HOSTNAME");
   if (help != nullptr) {
      /* the format is handed to snprintf() to build a host name, so it is checked
         here as well and not only where the bootstrap file is read */
      if (!sge_hostname_format_valid(help)) {
         DPRINTF_LAYER(COMMD_LAYER, "SGE_ADDRESS_FROM_HOSTNAME is not a usable format: %s", ocs::uti::or_null(help));
      } else if (cl_commlib_env_address_from_hostname.empty()) {
         cl_commlib_env_address_from_hostname = help;
      }
   }

   if (cl_com_setup_done) {
      duplicate_call = true;
      if (cl_com_handle_list != nullptr) {
         if (cl_com_handle_list->size() > 0) {
            if (cl_com_create_threads != t_mode) {
               different_thread_mode = true;
            }
         }
      }
   }

   // transition from the commlib's own log levels (CS-3534): any level above off switches the messages on
   if (const char *env_commlib_debug = getenv("SGE_COMMLIB_DEBUG");
       env_commlib_debug != nullptr && ocs::uti::parse_ulong_prefix(env_commlib_debug) > 0) {
      ocs_comm_enable_debug_messages();
   }
   cl_com_setup_done = true;
   setup_mutex_lock.unlock();

   if (duplicate_call) {
      DPRINTF_LAYER(COMMD_LAYER, "duplicate call to cl_com_setup_commlib()");
   }

   if (different_thread_mode) {
      DPRINTF_LAYER(COMMD_LAYER, "duplicate call to cl_com_setup_commlib() with different thread mode");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_COMMLIB_SETUP_ALREADY_CALLED,
                                        MSG_CL_COMMLIB_CANT_SWITCH_THREAD_MODE_WITH_EXISTING_HANDLES);
   } else {
      cl_com_create_threads = t_mode;
   }

   /* setup global application error list */
   ocs::uti::ScopedMutex error_list_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   if (cl_com_application_error_list == nullptr) {
      cl_com_application_error_list = new ocs::comm::ApplicationErrorList();
   }
   error_list_mutex_lock.unlock();

   /* setup global cl_com_handle_list */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);
   if (cl_com_handle_list == nullptr) {
      cl_com_handle_list = new ocs::comm::HandleList();
   }
   handle_list_mutex_lock.unlock();

   /* setup global host list */
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   if (cl_com_host_list == nullptr) {
      ocs::comm::HostList *created = nullptr;
      ret_val = ocs::comm::HostList::create(&created, CL_SHORT, nullptr, nullptr, 0, 0, 0);
      cl_com_host_list.reset(created);
      if (cl_com_host_list == nullptr) {
         host_list_mutex_lock.unlock();
         cl_com_cleanup_commlib();
         DRETURN(ret_val);
      }
   }
   host_list_mutex_lock.unlock();

   /* setup global endpoint list */
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   if (cl_com_endpoint_list == nullptr) {
      cl_com_endpoint_list = new ocs::comm::EndpointList();
   }
   endpoint_list_mutex_lock.unlock();

   /* setup global parameter list */
   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   if (cl_com_parameter_list == nullptr) {
      cl_com_parameter_list = new ocs::comm::ParameterList();
   }
   parameter_list_mutex_lock.unlock();

   /* setup global thread list */
   ocs::uti::ScopedMutex thread_list_mutex_lock("cl_com_thread_list_mutex", &cl_com_thread_list_mutex);
   switch (cl_com_create_threads) {
      case CL_NO_THREAD: {
         DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
         break;
      }
      case CL_RW_THREAD: {
         if (cl_com_thread_list == nullptr) {
            cl_com_thread_list = new ocs::comm::ThreadList();
            DPRINTF_LAYER(COMMD_LAYER, "starting trigger thread ...");

            {
               sigset_t old_sigmask;
               sge_thread_block_all_signals(&old_sigmask);

               ret_val = cl_com_thread_list->create_thread(&thread_p,
                                                           "trigger_thread", 1, cl_com_trigger_thread, nullptr, nullptr,
                                                           ocs::comm::ThreadType::COMMLIB);
               pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
            }

            if (ret_val != CL_RETVAL_OK) {
               thread_list_mutex_lock.unlock();
               DPRINTF_LAYER(COMMD_LAYER, "could not start trigger_thread");
               cl_com_cleanup_commlib();
               DRETURN(ret_val);
            }
         }
         break;
      }
   }
   thread_list_mutex_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "cl_comm_setup_commlib() done");
   cl_commlib_check_callback_functions();

   if (different_thread_mode) {
      DRETURN(CL_RETVAL_COMMLIB_SETUP_ALREADY_CALLED);
   }

   DRETURN(CL_RETVAL_OK);
}

/** @brief Shut the commlib down, once per process
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cleanup_commlib() {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_OK;
   ocs::comm::Thread *thread_p = nullptr;

   /* lock handle list mutex */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);

   if (cl_com_handle_list == nullptr) {
      handle_list_mutex_lock.unlock();
      /* cleanup already called or cl_com_setup_commlib() was not called */
      DRETURN(CL_RETVAL_PARAMS);
   }

   DPRINTF_LAYER(COMMD_LAYER, "cleanup commlib ...");

   cl_commlib_check_callback_functions(); /* flush all callbacks to application */

   /* shutdown all connection handle objects (and threads) */
   while (cl_com_handle_t *handle = cl_com_handle_list->first()) {
      const int shutdown_result = cl_commlib_shutdown_handle(handle, false);
      // a handle that could not be shut down stays first in the list: stop instead of trying it forever
      if (shutdown_result != CL_RETVAL_OK && cl_com_handle_list->first() == handle) {
         DPRINTF_LAYER(COMMD_LAYER, "cannot shut down handle, stopping commlib cleanup of the handles: %s",
                       ocs::comm::error_text(shutdown_result));
         break;
      }
   }

   DPRINTF_LAYER(COMMD_LAYER, "cleanup thread list ...");
   /* cleanup global thread list */
   ocs::uti::ScopedMutex thread_list_mutex_lock("cl_com_thread_list_mutex", &cl_com_thread_list_mutex);
   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
         break;
      case CL_RW_THREAD:
         DPRINTF_LAYER(COMMD_LAYER, "shutdown trigger thread ...");
         ret_val = cl_com_thread_list != nullptr ? cl_com_thread_list->delete_thread_by_id(1) : CL_RETVAL_PARAMS;
         if (ret_val != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "error shutting down trigger thread %s", ocs::comm::error_text(ret_val));
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "shutdown trigger thread OK");
         }
         break;
   }

   while (cl_com_thread_list != nullptr && (thread_p = cl_com_thread_list->first()) != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "cleanup of threads did not shutdown all threads ...");
      // a thread that cannot be deleted stays first in the list: stop instead of trying it forever
      const int delete_result = cl_com_thread_list->delete_thread(thread_p);
      if (delete_result != CL_RETVAL_OK && cl_com_thread_list->first() == thread_p) {
         DPRINTF_LAYER(COMMD_LAYER, "cannot delete thread, stopping commlib cleanup of the threads: %s",
                       ocs::comm::error_text(delete_result));
         break;
      }
   }

   delete cl_com_thread_list;
   cl_com_thread_list = nullptr;

   ocs::comm::Thread::delete_current_key();

   thread_list_mutex_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "cleanup thread list done");


   DPRINTF_LAYER(COMMD_LAYER, "cleanup handle list ...");

   /* cleanup global cl_com_handle_list */
   // a handle that could not be shut down may still be used by another thread: keep the list, as the old
   // raw list cleanup did with a list that was not empty
   if (cl_com_handle_list->size() == 0) {
      delete cl_com_handle_list;
      cl_com_handle_list = nullptr;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "handle list is not empty, keeping it, handles left: %d",
                    static_cast<int>(cl_com_handle_list->size()));
   }
   handle_list_mutex_lock.unlock();


   DPRINTF_LAYER(COMMD_LAYER, "cleanup endpoint list ...");
   ocs::uti::ScopedMutex endpoint_list_mutex_lock("cl_com_endpoint_list_mutex", &cl_com_endpoint_list_mutex);
   delete cl_com_endpoint_list;
   cl_com_endpoint_list = nullptr;
   endpoint_list_mutex_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "cleanup host list ...");
   ocs::uti::ScopedMutex host_list_mutex_lock("cl_com_host_list_mutex", &cl_com_host_list_mutex);
   // a thread that still resolves holds its own reference, the last one frees the cache (CS-3426)
   cl_com_host_list.reset();
   host_list_mutex_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "cleanup parameter list ...");
   ocs::uti::ScopedMutex parameter_list_mutex_lock("cl_com_parameter_list_mutex", &cl_com_parameter_list_mutex);
   delete cl_com_parameter_list;
   cl_com_parameter_list = nullptr;
   parameter_list_mutex_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "cleanup application error list ...");
   ocs::uti::ScopedMutex error_list_mutex_lock("cl_com_error_mutex", &cl_com_error_mutex);
   delete cl_com_application_error_list;
   cl_com_application_error_list = nullptr;
   error_list_mutex_lock.unlock();

   ocs::uti::ScopedMutex setup_mutex_lock("cl_com_setup_mutex", &cl_com_setup_mutex);
   // the debug host lists stay until the process exits, see cl_com_get_resolvable_hosts()
   cl_commlib_env_address_from_hostname.clear();
   cl_com_setup_done = false;

   DRETURN(CL_RETVAL_OK);
}

/*TODO check this function , check locking */
/** @brief Set one of a handle's timeouts by number
 * @param handle the handle
 * @param parameter which timeout
 * @param value the value
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_set_connection_param(cl_com_handle_t *handle, int parameter, int value) {
   DENTER(COMMD_LAYER);
   if (handle != nullptr) {
      switch (parameter) {
         case HEARD_FROM_TIMEOUT:
            handle->last_heard_from_timeout = value;
            /* add a few seconds to actual HEARD_FROM_TIMEOUT, because we want to be sure that
               qmaster will find the execd when try to send a job at end of HEARD_FROM_TIMEOUT intervall */
            if (ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list(); endpoint_list != nullptr) {
               endpoint_list->set_entry_life_time(value + handle->open_connection_timeout);
               DPRINTF_LAYER(COMMD_LAYER, "setting entry life time to %d", value + handle->open_connection_timeout);
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "can't set new entry_life_time");
            }
            break;
      }
   }
   DRETURN(CL_RETVAL_OK);
}

/** @brief Set a process wide commlib switch
 * @param parameter which switch
 * @param value the value
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_set_global_param(cl_global_settings_params_t parameter, bool value) {
   DENTER(COMMD_LAYER);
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
   DRETURN(CL_RETVAL_OK);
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
   DENTER(COMMD_LAYER);
   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   if (format != nullptr) {
      cl_com_global_settings.address_from_hostname = format;
   } else {
      cl_com_global_settings.address_from_hostname.clear();
   }
   DRETURN(CL_RETVAL_OK);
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
   if (!cl_commlib_env_address_from_hostname.empty()) {
      return cl_commlib_env_address_from_hostname.c_str();
   }

   ocs::uti::ScopedMutex global_settings_lock("cl_com_global_settings_mutex", &cl_com_global_settings_mutex);
   const std::string &format = cl_com_global_settings.address_from_hostname;
   return format.empty() ? nullptr : format.c_str();
}

/** @brief Make every pending operation give up at once
 *
 * Safe to call from a signal handler, which is the point: it is how a process
 * being shut down stops waiting on peers that will never answer.
 *
 * @param flag true to abort, false to resume normal timeout handling
 *
 * @note Has no DENTER on purpose: it is called from signal handlers, and the trace output is not
 *       async-signal-safe (CS-3586).
 */
void cl_com_ignore_timeouts(bool flag) {
   /*
    * ATTENTION: This function must be signal handler save!!!
    * DO NOT call functions which call lock functions !!!
    */
   cl_ingore_timeout.store(flag);
}

/** @brief Is the abort flag set?
 * @return what #cl_com_ignore_timeouts was last given
 */
bool cl_com_get_ignore_timeouts_flag() {
   const bool ignore = cl_ingore_timeout.load();
   if (ignore) {
      DPRINTF_LAYER(COMMD_LAYER, "ignoring all communication timeouts");
   }
   return ignore;
}

/** @brief Build the state for an attaching debug client
 * @param new_setup receives it
 * @param dc_mode how much to send
 * @param dc_dump_flag include message payload
 * @param dc_app_log_level application log level to forward
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_create_debug_client_setup(cl_debug_client_setup_t **new_setup,
                                     cl_debug_client_t dc_mode,             /* debug_client_mode */
                                     bool dc_dump_flag,        /* flag for sending message data */
                                     int dc_app_log_level) {  /* application log level */

   cl_debug_client_setup_t *tmp_setup = nullptr;

   if (new_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*new_setup != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   // with an empty debug list; terminates on out of memory (CS-3105)
   tmp_setup = ocs::uti::create<cl_debug_client_setup_t>();

   /* set values */
   tmp_setup->dc_mode = dc_mode;
   tmp_setup->dc_dump_flag = dc_dump_flag;
   tmp_setup->dc_app_log_level = dc_app_log_level;

   *new_setup = tmp_setup;

   return CL_RETVAL_OK;
}

/** @brief Release that state
 * @param dc_setup the state, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_debug_client_setup(cl_debug_client_setup_t **dc_setup) {
   if (dc_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*dc_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::destroy(*dc_setup);
   return CL_RETVAL_OK;
}

/** @brief Free the carriers of a handle whose ready messages are all gone (CS-3627)
 *
 * The application took the messages of such a carrier, or the message timeout sweep discarded them, so no entry
 * of the received message queue should name it any more. An entry that still does is removed with the carrier,
 * so that the queue never names a freed connection.
 *
 * @param handle the handle; the caller holds its messages ready mutex
 * @param received_queue_lock the token of the received message queue lock of the handle
 * @return nothing
 */
static void
ocs_comm_free_drained_carriers(cl_com_handle_t *handle,
                               const ocs::comm::ReceivedMessageQueue::Lock &received_queue_lock) {
   std::erase_if(handle->parked_connections, [handle, &received_queue_lock](ocs::comm::Connection *carrier) {
      if (carrier->received_message_list->size() != 0) {
         return false;
      }
      while (handle->received_message_queue->remove_first(received_queue_lock, carrier)) {
         DPRINTF_LAYER(COMMD_LAYER, "removing a queue entry without message of a closed connection");
         handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
      }
      DPRINTF_LAYER(COMMD_LAYER, "all unread messages of a closed connection are gone, freeing their carrier");
      ocs::uti::destroy(carrier);
      return true;
   });
   handle->parked_connection_count.store(handle->parked_connections.size(), std::memory_order_relaxed);
}

/** @brief Keep the ready messages of a connection that is closed for the application (CS-3627)
 *
 * The messages the connection received completely stay ready, in their order: they move with the received message
 * list into a carrier, a connection object without socket that also takes the peer and the message ids, and the
 * entries of the received message queue name the carrier instead of the connection, at their old places, so they
 * keep their order also relative to the messages of a new connection of the same endpoint. Deleted are: messages
 * which were not received completely; responses (a message response id is set), because message ids count per
 * connection, so a waiter on a new connection of the same endpoint would take one for the answer to its own request,
 * or get a protocol error; messages that ask for an acknowledge (#CL_MIH_MAT_ACK, #CL_MIH_MAT_SYNC): the commlib
 * acknowledged them on arrival (CL_DO_SEND_ACK_AT_COMMLIB_LAYER), so their sender considers them delivered and
 * handles the outcome itself, e.g. qrsh -inherit in sge_qexec.cc, and a late processing would start a task without
 * its qrsh; and all messages of a connection the application closed with
 * cl_commlib_close_connection() without returning for messages. Kept are the messages without acknowledge, e.g.
 * the deregistration of an event client.
 *
 * cl_commlib_receive_message() finds the messages of a carrier like those of an open connection, except when it
 * waits for a response (a carrier holds none); it sends no acknowledge for them, because the carrier is not in the
 * connection list, and hands them out with the message id #CL_DEFINE_PARKED_MESSAGE_ID, so that an answer is
 * dropped instead of reaching a new connection of the same endpoint. Like every ready message, a kept one
 * lives until the application takes it or the message timeout of the handle discards it (see
 * cl_commlib_app_message_queue_cleanup()); carriers do not count against the connection limit of the handle.
 * The message timeout (#CL_DEFINE_MESSAGE_TIMEOUT, 3600 s) is deliberately the only bound: there is no limit on
 * the number or size of the kept messages, as there is none on the ready messages of an open connection.
 *
 * @param handle the handle; the caller holds its messages ready mutex
 * @param connection the connection, taken out of the connection list; it keeps no received message list if a
 *        carrier took it
 * @param received_queue_lock the token of the received message queue lock of the handle
 * @return nothing
 */
static void
ocs_comm_park_ready_messages(cl_com_handle_t *handle, ocs::comm::Connection *connection,
                             const ocs::comm::ReceivedMessageQueue::Lock &received_queue_lock) {
   if (connection->received_message_list == nullptr) {
      return;
   }

   // keep the ready requests without acknowledge, delete the other messages: those not received completely; the
   // responses, whose message ids belong to the closed connection and would be taken for answers on a new one; those
   // whose sender waits for an acknowledge it cannot get any more; all of them if the application closed the
   // connection discarding its messages
   std::size_t ready = 0;
   {
      const ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
      const ocs::comm::MessageList::Messages &received =
         connection->received_message_list->messages(received_list_lock);
      // the iterator moves on before its message is removed; removing a message leaves the others in place
      for (auto it = received.begin(); it != received.end();) {
         cl_com_message_t *message = *it;
         ++it;
         const bool is_ready = message->message_state == CL_MS_READY;
         const bool wants_ack = message->message_mat == CL_MIH_MAT_ACK || message->message_mat == CL_MIH_MAT_SYNC;
         if (is_ready && message->message_response_id == 0 && !wants_ack && !connection->discard_unread_on_close) {
            ready++;
         } else {
            if (is_ready) {
               const char *what = message->message_response_id != 0 ? "response"
                                  : wants_ack ? "message awaiting acknowledge" : "message";
               DPRINTF_LAYER(COMMD_LAYER, "deleting unread %s of closed connection", what);
               handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
               handle->received_message_queue->remove_first(received_queue_lock, connection);
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "deleting incompletely received message of closed connection");
            }
            connection->received_message_list->remove(received_list_lock, message);
            cl_com_free_message(&message);
         }
      }
   }
   if (ready == 0) {
      return;
   }

   // the carrier is value-initialised like a new connection: no socket, no buffers, serial 0 (none)
   ocs::comm::Connection *carrier = ocs::uti::create<ocs::comm::Connection>();
   carrier->is_carrier = true;
   carrier->handler = handle;
   carrier->framework_type = CL_CT_UNDEFINED;
   carrier->connection_type = CL_COM_UNDEFINED;
   carrier->data_flow_type = connection->data_flow_type;
   carrier->connection_state = CL_CLOSING;
   carrier->connection_sub_state = CL_COM_SHUTDOWN_DONE;
   carrier->last_send_message_id = connection->last_send_message_id;
   carrier->last_received_message_id = connection->last_received_message_id;
   carrier->remote = std::move(connection->remote);
   carrier->received_message_list = std::move(connection->received_message_list);
   carrier->send_message_list.reset(ocs::uti::create<ocs::comm::MessageList>());

   const std::size_t moved = handle->received_message_queue->replace(received_queue_lock, connection, carrier);
   if (moved != ready) {
      // not expected: a message without queue entry would never be taken and never leave the carrier, an entry
      // without message is removed when the carrier is freed
      DPRINTF_LAYER(COMMD_LAYER, "closed connection has %d ready messages but %d queue entries", (int) ready,
                    (int) moved);
      const ocs::comm::MessageList::Lock received_list_lock = carrier->received_message_list->lock();
      while (carrier->received_message_list->size(received_list_lock) > moved) {
         cl_com_message_t *message = carrier->received_message_list->last(received_list_lock);
         carrier->received_message_list->remove(received_list_lock, message);
         cl_com_free_message(&message);
      }
   }
   handle->parked_connections.push_back(carrier);
   handle->parked_connection_count.store(handle->parked_connections.size(), std::memory_order_relaxed);
   if (carrier->remote != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "keeping %d unread message(s) of closed connection to \"%s/%s/%d\"", (int) ready,
                    carrier->remote->comp_host.c_str(), carrier->remote->comp_name.c_str(),
                    (int) carrier->remote->comp_id);
   }
}

/** @brief Delete the unread messages of the closed connections of a handle and free their carriers (CS-3627)
 *
 * Called by cl_commlib_shutdown_handle() after the last connection was closed: the handle goes, and with it the
 * messages nobody took.
 *
 * @param handle the handle, may be nullptr
 * @return nothing
 */
static void
ocs_comm_discard_parked_connections(cl_com_handle_t *handle) {
   if (handle == nullptr || handle->received_message_queue == nullptr) {
      return;
   }
   // lock order: messages ready mutex, received message queue, received message list (@ref commlib_lock_order)
   ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
   const ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
   for (ocs::comm::Connection *carrier : handle->parked_connections) {
      {
         const ocs::comm::MessageList::Lock received_list_lock = carrier->received_message_list->lock();
         cl_com_message_t *message = nullptr;
         while ((message = carrier->received_message_list->take_first(received_list_lock)) != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "deleting unread message of closed connection at handle shutdown");
            cl_com_free_message(&message);
         }
      }
      while (handle->received_message_queue->remove_first(received_queue_lock, carrier)) {
         handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
      }
      ocs::uti::destroy(carrier);
   }
   handle->parked_connections.clear();
   handle->parked_connection_count.store(0, std::memory_order_relaxed);
}

/** @brief Release every connection that has finished closing
 *
 * A connection is not freed the moment it closes - it may still be referenced
 * from a message queue - so the service thread sweeps them here instead.
 *
 * One walk under the connection list lock drives the close state of every connection with
 * ocs::comm::ConnectionList::take_if() and takes the connections that are shut down and not polled at the moment
 * out of the list and its index. They are closed after the list is unlocked, under the messages ready mutex and the
 * received message queue lock, so that cl_commlib_receive_message() never meets a freed connection in the queue.
 * The messages a connection had ready for the application are not deleted with it but kept in a carrier until the
 * application takes them (CS-3627, see ocs_comm_park_ready_messages()); carriers whose messages are gone are freed
 * here as well.
 *
 * @param handle the handle
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code; when connections were taken out, the result of
 *         closing them. The callers ignore it.
 */
int cl_connection_list_destroy_connections_to_close(cl_com_handle_t *handle) {
   int ret_val = CL_RETVAL_OK;
   const bool timeout_flag = cl_com_get_ignore_timeouts_flag();
   struct timeval now;

   if (handle == nullptr || handle->connection_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   gettimeofday(&now, nullptr);
   const auto close_state = [handle, timeout_flag, &now, &ret_val](ocs::comm::Connection *connection) noexcept {
      if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
         if (connection->connection_state == CL_CONNECTED &&
             connection->connection_sub_state != CL_COM_WORK) {

            /*
             * This is for connections which are not in in CL_COM_WORK state. Connections
             * will be closed when they reach close connection timeout ...
             */
            if (connection->connection_close_time.tv_sec == 0) {
               /* there is no timeout set, set connection close time for this connection */
               gettimeofday(&(connection->connection_close_time), nullptr);
               connection->connection_close_time.tv_sec += handle->close_connection_timeout;
            }
            /*
             * Timeouts are ignored (e.g. after SIGTERM): the close handshake is not waited for,
             * but a CCM which is not written yet gets a short time to be written. Closing the
             * connection at once would delete it, the peer would see an abrupt close instead
             * of an orderly one. If the handle asks for it, the CCRM of a connection the handle
             * opened is waited for in the same time, see cl_com_close_handshake_pending().
             */
            const bool handshake_pending = cl_com_close_handshake_pending(handle, connection);
            if (timeout_flag && handshake_pending) {
               const time_t close_time = now.tv_sec + CL_DEFINE_CCM_WRITE_IGNORED_TIMEOUTS;
               if (connection->connection_close_time.tv_sec > close_time) {
                  connection->connection_close_time.tv_sec = close_time;
               }
            }

            // an acknowledged message nobody checked does not hold up the close (CS-3458)
            if (connection->received_message_list->size() == 0 &&
                connection->send_message_list->size_holding_close() == 0 &&
                connection->connection_sub_state == CL_COM_DONE) {
               connection->connection_state = CL_CLOSING;
               connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               DPRINTF_LAYER(COMMD_LAYER, "setting connection state to close this connection");
            } else {
               if (connection->connection_close_time.tv_sec <= now.tv_sec ||
                   (timeout_flag && !handshake_pending)) {
                  DPRINTF_LAYER(COMMD_LAYER, "close connection timeout - shutdown of connection");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  DPRINTF_LAYER(COMMD_LAYER, "setting connection state to close this connection");
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "waiting for connection close handshake");
               }
            }
         }
      }

      /* check connection timeout time */
      if (connection->connection_state == CL_CONNECTED ||
          connection->connection_state == CL_OPENING ||
          connection->connection_state == CL_CONNECTING) {
         if (connection->last_transfer_time.tv_sec + handle->connection_timeout <= now.tv_sec) {
            switch (connection->data_flow_type) {
               case CL_CM_CT_MESSAGE: {
                  DPRINTF_LAYER(COMMD_LAYER, "got connection transfer timeout ...");
                  if (connection->connection_state == CL_CONNECTED) {
                     if (connection->was_opened) {
                        DPRINTF_LAYER(COMMD_LAYER, "client connection ignores connection transfer timeout");
                     } else {
                        DPRINTF_LAYER(COMMD_LAYER, "connection timeout! Shutdown connection to: \"%s/%s/%d\"",
                                      connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                                      (int) connection->remote->comp_id);
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     DPRINTF_LAYER(COMMD_LAYER, "closing unconnected connection object");
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               }
                  break;
               case CL_CM_CT_STREAM: {
                  DPRINTF_LAYER(COMMD_LAYER, "ignore connection transfer timeout for stream connection");
                  if (connection->remote != nullptr) {
                     DPRINTF_LAYER(COMMD_LAYER, "component host: %s", connection->remote->comp_host.c_str());
                     DPRINTF_LAYER(COMMD_LAYER, "component name: %s", connection->remote->comp_name.c_str());
                     DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) connection->remote->comp_id);
                  }
               }
                  break;
               case CL_CM_CT_UNDEFINED: {
                  DPRINTF_LAYER(COMMD_LAYER, "got connection transfer timeout for undefined connection type");
                  if (connection->local != nullptr) {
                     DPRINTF_LAYER(COMMD_LAYER, "closing local connection object %s",
                                   connection->local->comp_host.c_str());
                     DPRINTF_LAYER(COMMD_LAYER, "component name: %s", connection->local->comp_name.c_str());
                     DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) connection->local->comp_id);
                  } else {
                     DPRINTF_LAYER(COMMD_LAYER, "removing undefined connection object");
                  }
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
                  break;
            }
         }
      }

      /*
       * This code will do the cleanup for connections in CL_CLOSING state. Connections are dechained
       * and removed after unlocking the connection list
       */
      if (connection->connection_state == CL_CLOSING) {
         if (connection->connection_sub_state == CL_COM_DO_SHUTDOWN) {
            ret_val = connection->complete_shutdown();
            if (ret_val != CL_RETVAL_OK) {
               if (connection->connection_close_time.tv_sec <= now.tv_sec ||
                   timeout_flag) {
                  DPRINTF_LAYER(COMMD_LAYER, "close connection timeout - skipping another connection shutdown");
                  connection->connection_sub_state = CL_COM_SHUTDOWN_DONE;
               } else {
                  if (ret_val == CL_RETVAL_UNCOMPLETE_READ || ret_val == CL_RETVAL_UNCOMPLETE_WRITE) {
                     DPRINTF_LAYER(COMMD_LAYER, "cl_com_connection_complete_shutdown() returned: %s",
                                   ocs::comm::error_text(ret_val));
                     return false; /* skip this connection this time */
                  }
                  DPRINTF_LAYER(COMMD_LAYER, "skipping another connection shutdown, last one returned: %s",
                                ocs::comm::error_text(ret_val));
               }
            }
            connection->connection_sub_state = CL_COM_SHUTDOWN_DONE;
         }

         if (connection->is_read_selected || connection->is_write_selected) {
            /* 
             * If a connection is in selected read/write mode we should not delete the
             * connection since some functions have a cached connection pointer to this 
             * connections and release the connection list lock.
             */
            DPRINTF_LAYER(COMMD_LAYER, "connection is selected, will not remove now!");
            return false; /* skip this connection this time */
         }

         /* We can remove and delete this connection */
         handle->statistic->bytes_sent += connection->statistic->bytes_sent;
         handle->statistic->bytes_received += connection->statistic->bytes_received;
         handle->statistic->real_bytes_sent += connection->statistic->real_bytes_sent;
         handle->statistic->real_bytes_received += connection->statistic->real_bytes_received;
         return true;
      }
      return false;
   };
   // the connections are out of the list and its index once take_if() returns
   const std::vector<ocs::comm::Connection *> to_close = handle->connection_list->take_if(connection_list_lock,
                                                                                         close_state);
   connection_list_lock.unlock();

   /* ATTENTION: This code is executed without having the connection list lock !!! */
   if (!to_close.empty() || handle->parked_connection_count.load(std::memory_order_relaxed) != 0) {
      // lock order: messages ready mutex, received message queue, received message list (@ref commlib_lock_order)
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
      ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
      ocs_comm_free_drained_carriers(handle, received_queue_lock);
      for (ocs::comm::Connection *connection : to_close) {
         cl_com_message_t *message = nullptr;

         // the ready messages stay for the application, the others are deleted (CS-3627)
         ocs_comm_park_ready_messages(handle, connection, received_queue_lock);

         /* remove all messages from send_message_list */
         ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
         while ((message = connection->send_message_list->take_first(send_list_lock)) != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "deleting unsend message for connection");
            cl_com_free_message(&message);
         }
         send_list_lock.unlock();

         /* close connection and free stuff */
         if ((ret_val = ocs::comm::Connection::destroy(&connection)) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "error closing connection");
         }
      }
      received_queue_lock.unlock();
   }
   return ret_val;
}

/** @brief Install the process wide SSL configuration
 * @param new_config the certificates and keys
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_specify_ssl_configuration(const ocs::comm::SslSetup *new_config) {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_OK;

   ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
   if (cl_com_ssl_setup_config != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "resetting ssl setup configuration");
      cl_com_ssl_setup_config.reset();
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "setting ssl setup configuration");
   }
   ret_val = ocs::comm::SslSetup::copy(&cl_com_ssl_setup_config, new_config);
   if (ret_val != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "Cannot set ssl setup configuration! Reason: %s", ocs::comm::error_text(ret_val));
   }
   ssl_setup_lock.unlock();

   DRETURN(ret_val);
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
int cl_com_update_ssl_configuration(const ocs::comm::SslSetup *new_config) {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_OK;

   ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
   if (cl_com_ssl_setup_config != nullptr) {
#if defined(OCS_WITH_OPENSSL)
      DPRINTF_LAYER(COMMD_LAYER, "updating ssl setup configuration");
      // update the client certificate
      if (new_config->ssl_client_cert_file) {
         cl_com_ssl_setup_config->ssl_client_cert_file = new_config->ssl_client_cert_file;
      }
      // so far no need to update further properties
#endif
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "ssl configuration does not (yet) exist, cannot update it");
      ret_val = CL_RETVAL_PARAMS;
   }
   ssl_setup_lock.unlock();

   DRETURN(ret_val);
}

/**
 * @brief Start the read or the write thread of a handle with its thread data
 *
 * The thread data is owned here until the thread runs; from then on the thread frees it, through the cleanup
 * function when it is cancelled and at its normal end. A thread that never ran, because pthread_create() or the setup
 * before it failed, leaves the data here, and it is freed (CS-3468). This relies on CL_RETVAL_THREAD_START_TIMEOUT
 * being the only failure ocs::comm::Thread::start() reports after pthread_create().
 *
 * @param handle the handle the thread works for
 * @param name the name of the thread
 * @param id the id of the thread
 * @param start_routine cl_com_handle_read_thread or cl_com_handle_write_thread
 * @param thread receives the settings of the thread, nullptr if it was not started
 * @return the result of ocs::comm::ThreadList::create_thread()
 */
static int
ocs_commlib_start_rw_thread(cl_com_handle_t *handle, const char *name, const int id,
                            void *(*start_routine)(void *), ocs::comm::Thread **thread) {
   // out of memory terminates the process (CS-3105)
   std::unique_ptr<cl_com_thread_data_t> thread_data(ocs::uti::create<cl_com_thread_data_t>());
   thread_data->handle = handle;

   sigset_t old_sigmask;
   sge_thread_block_all_signals(&old_sigmask);
   const int ret = cl_com_thread_list->create_thread(thread, name, id, start_routine,
                                                     cl_thread_read_write_thread_cleanup_function, thread_data.get(),
                                                     ocs::comm::ThreadType::COMMLIB);
   pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
   if (ret == CL_RETVAL_OK || ret == CL_RETVAL_THREAD_START_TIMEOUT) {
      // the thread ran: it frees the data itself, also when it was cancelled after a start timeout
      thread_data.release();
   }
   return ret;
}

/**
 * @brief Create a participant
 *
 * Creates a commlib handle, sets up its lists, its TLS contexts and, depending on cl_com_create_threads,
 * its service, read and write threads, and appends it to cl_com_handle_list. The handle list is locked
 * for the whole setup, cl_com_ssl_setup_mutex inside it while the TLS contexts are created. Both are
 * held by scoped guards, so an exception thrown during the setup does not leave them locked. When a handle thread
 * cannot be started, the handle list is released, the threads already started are stopped and joined and the
 * connections they accepted are closed before the handle is freed (CS-3467).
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
   DENTER(COMMD_LAYER);
   int thread_start_error = 0;
   cl_com_handle_t *new_handle = nullptr;
   int return_value = CL_RETVAL_OK;
   int usec_rest = 0;
   int full_usec_seconds = 0;
   int sec_param = 0;
   char help_buffer[80];
   std::string local_hostname;
   struct in_addr local_addr;
   struct rlimit application_rlimits;

   cl_commlib_check_callback_functions();

   if (cl_com_handle_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "cl_com_setup_commlib() not called");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      DRETURN(nullptr);
   }

   if (component_name == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "component name is nullptr");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_PARAMS;
      }
      DRETURN(nullptr);
   }

   if (service_provider && component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "service can't use component id 0");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, nullptr);
      if (commlib_error) {
         *commlib_error = CL_RETVAL_PARAMS;
      }
      DRETURN(nullptr);
   }

   /* first lock handle list */
   ocs::comm::HandleList::Lock handle_list_lock = cl_com_handle_list->lock();
   // room for the new handle before its threads start, so that appending it at the end cannot fail
   cl_com_handle_list->reserve_one_more(handle_list_lock);

   for (const cl_com_handle_t *handle : cl_com_handle_list->handles(handle_list_lock)) {
      const cl_com_endpoint_t *local_endpoint = handle->local.get();

      if (local_endpoint->comp_id == component_id) {
         if (local_endpoint->comp_name == component_name) {
            /* we have this handle already in list */
            DPRINTF_LAYER(COMMD_LAYER, "component not unique");
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE, nullptr);
            handle_list_lock.unlock();
            if (commlib_error) {
               *commlib_error = CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE;
            }
            DRETURN(nullptr);
         }
      }
   }

   return_value = ocs::comm::HostResolve::gethostname(&local_hostname, &local_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(return_value));
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = return_value;
      }
      DRETURN(nullptr);
   }
   DPRINTF_LAYER(COMMD_LAYER, "local host name is %s", local_hostname.c_str());

   // value-initialised, every pointer nullptr; owning members (TLS contexts, debug client setup) are released by
   // ocs::uti::destroy() on the error paths below and in cl_commlib_shutdown_handle(). Out of memory terminates the
   // process (CS-3105), here and below
   new_handle = ocs::uti::create<cl_com_handle_t>();

   /* setup SSL configuration */
   switch (framework) {
      case CL_CT_UNDEFINED:
      case CL_CT_TCP:
         break;
      case CL_CT_SSL_TLS: {
         ocs::uti::ScopedMutex ssl_setup_lock("cl_com_ssl_setup_mutex", &cl_com_ssl_setup_mutex);
         if (cl_com_ssl_setup_config == nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "use cl_com_specify_ssl_configuration() to specify a ssl configuration");
            ocs::uti::destroy(new_handle);
            handle_list_lock.unlock();
            if (commlib_error) {
               *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
            }
            ssl_setup_lock.unlock();
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
            DRETURN(nullptr);
         }
#if defined(OCS_WITH_OPENSSL)
         std::string error;
         // the process wide setup is a copy made by ocs::comm::SslSetup::copy(), so every name is set
         std::string cert_path{cl_com_ssl_setup_config->ssl_server_cert_file.value_or("")};
         std::string key_path{cl_com_ssl_setup_config->ssl_server_key_file.value_or("")};
         std::string client_cert_path{cl_com_ssl_setup_config->ssl_client_cert_file.value_or("")};
         std::string client_key_path{}; // we don't need a client key file
         // We first create the server context if required.
         // This will either create a certificate and key on the fly (qrsh),
         // or create a certificate and a key file if they do not exist.
         if (service_provider) {
            if (!cert_path.empty() && !key_path.empty()) {
               // sge_qmaster or sge_execd
               new_handle->ssl_server_context.reset(
                       ocs::uti::OpenSSL::OpenSSLContext::create(true, cert_path, key_path, error, false));
            } else {
               // qrsh
               new_handle->ssl_server_context.reset(ocs::uti::OpenSSL::OpenSSLContext::create(error));
            }
            if (new_handle->ssl_server_context == nullptr) {
               ocs::uti::destroy(new_handle);
               handle_list_lock.unlock();
               if (commlib_error) {
                  *commlib_error = CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT;
               }
               ssl_setup_lock.unlock();
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, error.c_str());
               DRETURN(nullptr);
            }
         }
         if (!client_cert_path.empty()) {
            new_handle->ssl_client_context.reset(ocs::uti::OpenSSL::OpenSSLContext::create(
                    false, client_cert_path, client_key_path, error, false));
            if (new_handle->ssl_client_context == nullptr && cl_com_ssl_setup_config->needs_client_cert) {
               ocs::uti::destroy(new_handle);
               handle_list_lock.unlock();
               if (commlib_error) {
                  *commlib_error = CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT;
               }
               ssl_setup_lock.unlock();
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, error.c_str());
               DRETURN(nullptr);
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



   new_handle->tcp_connect_mode = tcp_connect_mode;

   cl_debug_client_setup_t *debug_client_setup = nullptr;
   if ((return_value = cl_com_create_debug_client_setup(&debug_client_setup, CL_DEBUG_CLIENT_OFF, true, 0)) !=
       CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "can't setup debug client structure");
      ocs::uti::destroy(new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, nullptr);
      DRETURN(nullptr);
   }
   new_handle->debug_client_setup.reset(debug_client_setup);

   new_handle->messages_ready_for_read = 0;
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
         DPRINTF_LAYER(COMMD_LAYER, "no port specified, using next free port");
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
   new_handle->do_shutdown.store(0, std::memory_order_relaxed);  // no shutdown till now, not published yet
   new_handle->wait_for_ccrm_ignored_timeouts = false;
   new_handle->max_connection_count_reached = false;
   new_handle->max_connection_count_found_connection_to_close = false;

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
         DPRINTF_LAYER(COMMD_LAYER, "raised RLIMIT_NOFILE soft limit to hard limit: %d", (int) raised_nofile.rlim_cur);
      }
   }

   getrlimit(RLIMIT_NOFILE, &application_rlimits);

   new_handle->max_open_connections = (unsigned long) application_rlimits.rlim_cur;

   if (new_handle->max_open_connections < 32) {
      DPRINTF_LAYER(COMMD_LAYER, "too few file descriptors: %d", (int) new_handle->max_open_connections);
      ocs::uti::destroy(new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_TO_LESS_FILEDESCRIPTORS;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_TO_LESS_FILEDESCRIPTORS, nullptr);
      DRETURN(nullptr);
   }
   DPRINTF_LAYER(COMMD_LAYER, "max file descriptors on this system    : %d", (int) new_handle->max_open_connections);

   new_handle->max_open_connections = new_handle->max_open_connections - 20;

   DPRINTF_LAYER(COMMD_LAYER, "max. used descriptors for communication: %d", (int) new_handle->max_open_connections);

   new_handle->max_con_close_mode = CL_ON_MAX_COUNT_OFF;
   new_handle->app_condition = nullptr;
   new_handle->read_condition = nullptr;
   new_handle->write_condition = nullptr;
   new_handle->service_thread = nullptr;
   new_handle->read_thread = nullptr;
   new_handle->write_thread = nullptr;


   new_handle->statistic = std::make_unique<cl_com_handle_statistic_t>();

   /* init time structures with current system time */
   gettimeofday(&(new_handle->statistic->last_update), nullptr);
   gettimeofday(&(new_handle->start_time), nullptr);
   gettimeofday(&(new_handle->last_message_queue_cleanup_time), nullptr);
   gettimeofday(&(new_handle->last_statistic_update_time), nullptr);
   gettimeofday(&(new_handle->last_trigger_work_time), nullptr);

   // members of the handle (CS-976); a mutex whose initialisation failed is not destroyed
   if (pthread_mutex_init(&new_handle->messages_ready_mutex, nullptr) != 0) {
      ocs::uti::destroy(new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MUTEX_ERROR;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MUTEX_ERROR, nullptr);
      DRETURN(nullptr);
   }

   if (pthread_mutex_init(&new_handle->connection_list_mutex, nullptr) != 0) {
      pthread_mutex_destroy(&new_handle->messages_ready_mutex);
      ocs::uti::destroy(new_handle);
      handle_list_lock.unlock();
      if (commlib_error) {
         *commlib_error = CL_RETVAL_MUTEX_ERROR;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MUTEX_ERROR, nullptr);
      DRETURN(nullptr);
   }

   new_handle->local.reset(cl_com_create_endpoint(local_hostname.c_str(), component_name, component_id, &local_addr));
   if (new_handle->local == nullptr) {
      pthread_mutex_destroy(&new_handle->connection_list_mutex);
      pthread_mutex_destroy(&new_handle->messages_ready_mutex);
      ocs::uti::destroy(new_handle);
      handle_list_lock.unlock();
      // the component name is too long, cl_com_create_endpoint() logged it
      if (commlib_error) {
         *commlib_error = CL_RETVAL_PARAMS;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, nullptr);
      DRETURN(nullptr);
   }

   new_handle->send_message_queue.reset(ocs::uti::create<ocs::comm::SendMessageQueue>());
   new_handle->received_message_queue.reset(ocs::uti::create<ocs::comm::ReceivedMessageQueue>());
   new_handle->connection_list.reset(ocs::uti::create<ocs::comm::ConnectionList>());

   if (new_handle->service_provider) {
      /* create service */
      ocs::comm::Connection *new_con = nullptr;

      DPRINTF_LAYER(COMMD_LAYER, "creating service ...");
      return_value = cl_com_setup_connection(new_handle, &new_con);

      if (return_value != CL_RETVAL_OK) {
         ocs::comm::Connection::destroy(&new_con);
         pthread_mutex_destroy(&new_handle->connection_list_mutex);
         pthread_mutex_destroy(&new_handle->messages_ready_mutex);
         ocs::uti::destroy(new_handle);
         handle_list_lock.unlock();
         if (commlib_error) {
            *commlib_error = return_value;
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
         DRETURN(nullptr);
      }

      /* autoclose is not used for service connection */
      new_con->data_flow_type = CL_CM_CT_STREAM;
      new_con->auto_close_type = CL_CM_AC_UNDEFINED;
      new_con->handler = new_handle;

      return_value = new_con->listen(new_handle->local.get());
      if (return_value != CL_RETVAL_OK) {
         new_con->stop_listen();
         ocs::comm::Connection::destroy(&new_con);
         pthread_mutex_destroy(&new_handle->connection_list_mutex);
         pthread_mutex_destroy(&new_handle->messages_ready_mutex);

         ocs::uti::destroy(new_handle);
         handle_list_lock.unlock();
         if (commlib_error) {
            *commlib_error = return_value;
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
         DRETURN(nullptr);
      }

      new_handle->service_handler = new_con;


      /* Set handle service port, when we use random port */
      if (new_handle->service_port == 0) {
         int service_port = 0;
         if (new_con->get_service_port(&service_port) == CL_RETVAL_OK) {
            new_handle->service_port = service_port;
         }
      }
   }

   // the file descriptor list lives as long as the handle and is made before the handle threads start, which read
   // the pointer without a lock
   new_handle->file_descriptor_list.reset(ocs::uti::create<ocs::comm::FdList>());

   /* create handle thread */
   thread_start_error = 0;
   switch (cl_com_create_threads) {
      case CL_NO_THREAD: {
         DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
         break;
      }
      case CL_RW_THREAD: {
         if (cl_com_thread_list == nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "no thread list, cl_com_setup_commlib() was not called with threads");
            return_value = CL_RETVAL_PARAMS;
            thread_start_error = 1;
            break;
         }
         DPRINTF_LAYER(COMMD_LAYER, "creating read condition ...");
         return_value = ocs::comm::ThreadCondition::create(&new_handle->read_condition);
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not setup read condition");
            thread_start_error = 1;
            break;
         }

         DPRINTF_LAYER(COMMD_LAYER, "creating application read condition ...");
         return_value = ocs::comm::ThreadCondition::create(&new_handle->app_condition);
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not setup application read condition");
            thread_start_error = 1;
            break;
         }

         DPRINTF_LAYER(COMMD_LAYER, "creating write condition ...");
         return_value = ocs::comm::ThreadCondition::create(&new_handle->write_condition);
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not setup write condition");
            thread_start_error = 1;
            break;
         }


         // write and read thread first: they and the service thread wake each other through the thread pointers of
         // the handle, and the service thread accepts the first connection (CS-3808)
         DPRINTF_LAYER(COMMD_LAYER, "starting handle write thread ...");
         snprintf(help_buffer, 80, "%s_write", new_handle->local->comp_name.c_str());
         {
            ocs::comm::Thread *thread = nullptr;
            return_value = ocs_commlib_start_rw_thread(new_handle, help_buffer, 2, cl_com_handle_write_thread, &thread);
            new_handle->write_thread = thread;
         }
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not start handle write thread");
            thread_start_error = 1;
            break;
         }

         DPRINTF_LAYER(COMMD_LAYER, "starting handle read thread ...");
         snprintf(help_buffer, 80, "%s_read", new_handle->local->comp_name.c_str());
         {
            ocs::comm::Thread *thread = nullptr;
            return_value = ocs_commlib_start_rw_thread(new_handle, help_buffer, 3, cl_com_handle_read_thread, &thread);
            new_handle->read_thread = thread;
         }
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not start handle read thread");
            thread_start_error = 1;
            break;
         }

         DPRINTF_LAYER(COMMD_LAYER, "starting handle service thread ...");
         snprintf(help_buffer, 80, "%s_service", new_handle->local->comp_name.c_str());
         {
            sigset_t old_sigmask;
            sge_thread_block_all_signals(&old_sigmask);

            ocs::comm::Thread *thread = nullptr;
            return_value = cl_com_thread_list->create_thread(&thread, help_buffer, 2, cl_com_handle_service_thread,
                                                             nullptr, (void *) new_handle,
                                                             ocs::comm::ThreadType::COMMLIB);
            new_handle->service_thread = thread;

            pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
         }
         if (return_value != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "could not start handle service thread");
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
      // the handle is not listed, nobody can find it; the handle list lock is not needed for the teardown
      handle_list_lock.unlock();
      if (cl_com_create_threads == CL_RW_THREAD) {
         // threads that were started before the failing one use the handle: stop and join them first (CS-3467)
         cl_commlib_delete_handle_threads(new_handle);
         for (ocs::comm::ThreadCondition::Ptr *condition : {&new_handle->write_condition, &new_handle->app_condition,
                                                             &new_handle->read_condition}) {
            if (*condition != nullptr) {
               ocs::comm::ThreadCondition::destroy(condition);
            }
         }
         // the read thread may have accepted connections meanwhile: close them as cl_commlib_shutdown_handle() does
         {
            const ocs::comm::ConnectionList::Lock connection_list_lock = new_handle->connection_list->lock();
            for (ocs::comm::Connection *connection : new_handle->connection_list->connections(connection_list_lock)) {
               connection->connection_state = CL_CLOSING;
               connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
            }
         }
         cl_connection_list_destroy_connections_to_close(new_handle);
         ocs_comm_discard_parked_connections(new_handle);
      }
      if (new_handle->service_handler != nullptr) {
         new_handle->service_handler->stop_listen();
         ocs::comm::Connection::destroy(&(new_handle->service_handler));
      }
      pthread_mutex_destroy(&new_handle->connection_list_mutex);
      pthread_mutex_destroy(&new_handle->messages_ready_mutex);
      ocs::uti::destroy(new_handle);
      if (commlib_error) {
         *commlib_error = return_value;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, return_value, nullptr);
      DRETURN(nullptr);
   }
   cl_com_handle_list->append(handle_list_lock, new_handle);
   handle_list_lock.unlock();
   DPRINTF_LAYER(COMMD_LAYER, "new handle created");
   if (commlib_error) {
      *commlib_error = CL_RETVAL_OK;
   }
   DRETURN(new_handle);
}

#if defined(OCS_WITH_OPENSSL)
/** @brief Has this handle's client context been renewed since last asked?
 * @param handle the handle
 * @return true when it was renewed
 */
bool cl_commlib_handle_ssl_client_context_refreshed(cl_com_handle_t *handle) {
   DENTER(COMMD_LAYER);
   bool ret = false;

   if (handle->ssl_client_context != nullptr) {
      ret = handle->ssl_client_context->is_cert_file_updated();
   }

   DRETURN(ret);
}

/** @brief Rebuild this handle's SSL client context from the current configuration
 * @param handle the handle
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_handle_update_ssl_client_context(cl_com_handle_t *handle) {
   DENTER(COMMD_LAYER);
   int return_value = CL_RETVAL_OK;

   std::string error;
   // we have an updated client cert file in the ssl setup
   std::string client_cert_path{cl_com_ssl_setup_config->ssl_client_cert_file.value_or("")};
   std::string client_key_path{}; // we don't need a client key file

   // create a new client context
   ocs::uti::OpenSSL::OpenSSLContext *new_context = nullptr;
   if (!client_cert_path.empty()) {
      new_context = ocs::uti::OpenSSL::OpenSSLContext::create(false, client_cert_path, client_key_path, error, false);

      if (new_context == nullptr) {
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_FRAMEWORK_INIT, error.c_str());
      } else {
         // if we have a new context, replace the old one by it; the old one goes to
         // OpenSSLContext::mark_context_for_deletion(), as it may still be used by open connections
         handle->ssl_client_context.reset(new_context);
      }
   }

   DRETURN(return_value);
}
#endif

/**
 * @brief Delete the write, read and service thread of a commlib handle
 *
 * The handle threads trigger each other with Thread::trigger_event(). A thread must not be
 * cleaned up and freed while another handle thread can still trigger it, therefore all threads
 * are first removed from the thread list, cancelled and joined, and only then their settings are
 * cleaned up and freed. Removing a thread hands its settings over to this function, which frees them at the end.
 *
 * @param handle the commlib handle whose threads are deleted
 * @return CL_RETVAL_OK or the error of the first thread that could not be joined or cleaned up
 */
static int cl_commlib_delete_handle_threads(cl_com_handle_t *handle) {
   ocs::comm::Thread *threads[] = {handle->write_thread, handle->read_thread, handle->service_thread};
   int ret_val = CL_RETVAL_OK;

   // other threads use these pointers, reset them before the threads are shut down
   handle->write_thread = nullptr;
   handle->read_thread = nullptr;
   handle->service_thread = nullptr;

   // the joined threads must leave the list, or a later ocs::comm::ThreadList::delete_thread() joins them again
   std::array<std::unique_ptr<ocs::comm::Thread>, std::size(threads)> owned;
   for (std::size_t i = 0; i < std::size(threads); ++i) {
      if (threads[i] != nullptr) {
         if (cl_com_thread_list != nullptr) {
            owned[i] = cl_com_thread_list->remove(threads[i]);
         }
         if (owned[i] == nullptr) {
            // joined below, but not freed: whoever holds the settings must not find them freed
            DPRINTF_LAYER(COMMD_LAYER, "handle thread is not in the thread list: %s", threads[i]->name().c_str());
            ret_val = CL_RETVAL_THREAD_NOT_FOUND;
         }
      }
   }

   for (ocs::comm::Thread *thread : threads) {
      if (thread != nullptr) {
         thread->cancel();
      }
   }
   for (ocs::comm::Thread *thread : threads) {
      if (thread != nullptr) {
         int ret = thread->join();
         if (ret != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "error joining handle thread %s", ocs::comm::error_text(ret));
            if (ret_val == CL_RETVAL_OK) {
               ret_val = ret;
            }
         }
      }
   }

   // all handle threads have terminated, none of them can trigger another one any more
   for (std::unique_ptr<ocs::comm::Thread> &thread : owned) {
      if (thread != nullptr) {
         int ret = thread->release();
         if (ret != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "error cleaning up handle thread %s", ocs::comm::error_text(ret));
            if (ret_val == CL_RETVAL_OK) {
               ret_val = ret;
            }
         }
         thread.reset();
      }
   }

   return ret_val;
}

/**
 * @brief Hand every message of the send queue of a handle to its connection, oldest first
 *
 * Runs under the lock of the send queue, so that two threads flushing it cannot reorder the messages. A message
 * that cannot be appended to a connection is dropped with its payload and logged.
 *
 * @param handle the handle
 * @param send_queue_lock the token of the send queue lock
 * @param log_each log every flushed message
 * @return nothing
 */
static void ocs_commlib_flush_send_queue(cl_com_handle_t *handle,
                                         const ocs::comm::SendMessageQueue::Lock &send_queue_lock,
                                         const bool log_each) {
   while (!handle->send_message_queue->empty(send_queue_lock)) {
      if (log_each) {
         DPRINTF_LAYER(COMMD_LAYER, "flushing send message queue ...");
      }
      ocs::comm::SendQueueEntry entry = handle->send_message_queue->pop(send_queue_lock);
      const cl_com_endpoint_t *destination = entry.destination;
      const int ret_val =
         destination == nullptr
            ? CL_RETVAL_UNKNOWN_ENDPOINT
            : cl_commlib_append_message_to_connection(handle, destination->comp_host.c_str(),
                                                      destination->comp_name.c_str(), destination->comp_id,
                                                      destination->addr, entry.ack_type, std::move(entry.payload),
                                                      entry.response_mid, entry.tag, nullptr, false);
      if (ret_val != CL_RETVAL_OK) {
         // a payload that was not taken goes with the entry
         DPRINTF_LAYER(COMMD_LAYER, "can't send message: %s", ocs::comm::error_text(ret_val));
      }
   }
}

/**
 * Maximum time in milliseconds cl_commlib_shutdown_handle() waits for the close handshakes when
 * timeouts are ignored, e.g. after SIGTERM. One second longer than the time a single connection
 * gets for it, so that the connections are closed by their own timeout.
 */
static constexpr int64_t CL_SHUTDOWN_CCM_WRITE_WAIT_MS =
   (CL_DEFINE_CCM_WRITE_IGNORED_TIMEOUTS + 1) * 1000;

/**
 * @brief Check whether a close handshake still has to be waited for when timeouts are ignored.
 *
 * See cl_com_close_handshake_pending(): a connection close message (CCM) is queued, but not yet
 * written, or the handle waits for the close response message (CCRM) of a connection it opened.
 *
 * @param handle the commlib handle, the connection list must not be locked by the caller
 * @return true if at least one connected message connection has a pending close handshake
 */
static bool cl_commlib_close_handshake_pending(cl_com_handle_t *handle) {
   const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
   for (const ocs::comm::Connection *connection : handle->connection_list->connections(lock)) {
      if (connection->data_flow_type == CL_CM_CT_MESSAGE &&
          connection->connection_state == CL_CONNECTED &&
          cl_com_close_handshake_pending(handle, connection)) {
         return true;
      }
   }
   return false;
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
 * none of them is held when the lists of the handle are freed.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_shutdown_handle(cl_com_handle_t *handle, bool return_for_messages) {
   DENTER(COMMD_LAYER);
   struct timeval now;
   bool connection_list_empty = false;
   bool trigger_write = false;
   int ret_val;

   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (cl_com_handle_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "cl_com_setup_commlib() not called");
      DRETURN(CL_RETVAL_PARAMS);
   }

   ocs::comm::HandleList::Lock handle_list_lock = cl_com_handle_list->lock();

   DPRINTF_LAYER(COMMD_LAYER, "shutting down handle ...");
   if (handle->do_shutdown.load(std::memory_order_acquire) == 0) {
      /* wait for connection close response message from each connection */
      /* get current timeout time */
      gettimeofday(&now, nullptr);
      handle->shutdown_timeout = now.tv_sec + handle->acknowledge_timeout + handle->close_connection_timeout;
   }

   /* flush send message queue */
   ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
   ocs_commlib_flush_send_queue(handle, send_queue_lock, true);
   send_queue_lock.unlock();

   if (return_for_messages) {
      // stop accepting new connections, don't delete any messages
      handle->do_shutdown.store(1, std::memory_order_release);
   } else {
      // stop accepting new connections, return not handled response messages in cl_commlib_receive_message()
      handle->do_shutdown.store(2, std::memory_order_release);
   }

   /* wait for empty connection list */
   int64_t handshake_deadline_ms = 0;
   while (!connection_list_empty) {
      bool have_message_connections = false;
      connection_list_empty = true;
      trigger_write = false;

      ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
      for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
         connection_list_empty = false;
         if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
            have_message_connections = true;
            /*
             * Send connection close message to connection
             */
            if (connection->connection_state == CL_CONNECTED &&
                connection->connection_sub_state == CL_COM_WORK) {
               connection->send_ccm_message();
               trigger_write = true;
               connection->connection_sub_state = CL_COM_SENDING_CCM;
            }

            DPRINTF_LAYER(COMMD_LAYER, "wait for connection removal, current state is %s",
                          connection->state_name());
            DPRINTF_LAYER(COMMD_LAYER, "wait for connection removal, current sub state is %s",
                          connection->sub_state_name());
         }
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
               ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
               if (handle->messages_ready_for_read != 0) {
                  messages_ready_lock.unlock();
                  /* return for messages */
                  if (return_for_messages) {
                     handle_list_lock.unlock();
                     DPRINTF_LAYER(COMMD_LAYER, "delivering MESSAGES");
                     DRETURN(CL_RETVAL_MESSAGE_IN_BUFFER);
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
                        DPRINTF_LAYER(COMMD_LAYER, "deleting message");
                        cl_com_free_message(&message);
                     }
                     if (sender != nullptr) {
                        DPRINTF_LAYER(COMMD_LAYER, "deleted message from: %s", sender->comp_host.c_str());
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
                  cl_commlib_trigger_thread_event(handle->write_thread);
               }

               ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
               if (handle->messages_ready_for_read != 0) {
                  messages_ready_lock.unlock();

                  if (return_for_messages) {
                     /* return for messages */
                     handle_list_lock.unlock();
                     DPRINTF_LAYER(COMMD_LAYER, "delivering MESSAGES");
                     DRETURN(CL_RETVAL_MESSAGE_IN_BUFFER);
                  } else {
                     /* delete messages */
                     cl_com_message_t *message = nullptr;
                     cl_com_endpoint_t *sender = nullptr;
                     cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
                     if (message != nullptr) {
                        DPRINTF_LAYER(COMMD_LAYER, "deleting message");
                        cl_com_free_message(&message);
                     }
                     if (sender != nullptr) {
                        DPRINTF_LAYER(COMMD_LAYER, "deleted message from: %s", sender->comp_host.c_str());
                        cl_com_free_endpoint(&sender);
                     }
                  }

               } else {
                  messages_ready_lock.unlock();
               }

               DPRINTF_LAYER(COMMD_LAYER, "APPLICATION WAITING for CCRM");
               // @todo CS-980 Do we really want to wait for the CCRM?
               // If there is a single client not responding, we will wait for the shutdown timeout (2 minutes)
               return_value = handle->read_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
               if (return_value == CL_RETVAL_CONDITION_WAIT_TIMEOUT) {
                  DPRINTF_LAYER(COMMD_LAYER, "APPLICATION GOT CONDITION WAIT TIMEOUT WHILE WAITING FOR CCRM");
               }
               break;
            }
         }

         /* shutdown stream connections when there are no more message connections */
         connection_list_lock.lock();
         for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
            connection_list_empty = false;
            if (connection->data_flow_type == CL_CM_CT_STREAM) {
               if (!have_message_connections) {
                  /* close stream connections after message connections */

                  if (handle->debug_client_setup->dc_mode != CL_DEBUG_CLIENT_OFF) {
                     /* don't close STREAM connection when there are debug clients
                     and debug data list is not empty */

                     if (handle->debug_client_setup->dc_debug_list.empty()) {
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     /* debug clients are not connected, just close stream connections */
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               }
            }
         }
         connection_list_lock.unlock();

         cl_commlib_handle_debug_clients(handle);
      }

      /*
       * check timeouts
       */
      gettimeofday(&now, nullptr);
      if (handle->shutdown_timeout <= now.tv_sec) {
         DPRINTF_LAYER(COMMD_LAYER, "got timeout while waiting for close response message");
         break;
      }
      if (cl_com_get_ignore_timeouts_flag()) {
         /*
          * Timeouts are ignored (e.g. after SIGTERM): don't wait for the close response
          * messages (CCRM) in general, a peer sends it only after its application has read
          * all messages. But the queued CCMs have to be written before the threads are
          * stopped and the connections are closed. Otherwise the peer sees an abrupt close
          * instead of an orderly one, e.g. sge_qmaster sets an execution host to unknown
          * only after max_unheard. A handle can ask to wait for the CCRM of the connections
          * it opened, see cl_com_set_wait_for_ccrm_ignored_timeouts().
          */
         const int64_t now_ms = static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_usec / 1000;
         if (handshake_deadline_ms == 0) {
            handshake_deadline_ms = now_ms + CL_SHUTDOWN_CCM_WRITE_WAIT_MS;
         }
         if (!cl_commlib_close_handshake_pending(handle)) {
            DPRINTF_LAYER(COMMD_LAYER, "timeouts are ignored, close handshakes done as far as needed");
            break;
         }
         if (now_ms >= handshake_deadline_ms) {
            DPRINTF_LAYER(COMMD_LAYER, "timeouts are ignored, stop waiting for close handshakes");
            break;
         }
         if (cl_com_create_threads == CL_RW_THREAD) {
            cl_commlib_trigger_thread_event(handle->write_thread);
         }
      }
   }

   /* ok now we shut down the handle */
   DPRINTF_LAYER(COMMD_LAYER, "shutdown of handle");

   /* remove handle from list */
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   if (!handle->connection_list->empty(connection_list_lock)) {
      DPRINTF_LAYER(COMMD_LAYER, "######### connection list is not empty ##########");
      DPRINTF_LAYER(COMMD_LAYER, "This means some clients are not correctly shutdown");
   }
   connection_list_lock.unlock();

   ret_val = cl_com_handle_list->remove(handle_list_lock, handle) ? CL_RETVAL_OK : CL_RETVAL_HANDLE_NOT_FOUND;
   handle_list_lock.unlock();


   /* only shutdown handle if handle was removed from list */
   if (ret_val == CL_RETVAL_OK) {
      /* delete handle thread */
      switch (cl_com_create_threads) {
         case CL_NO_THREAD: {
            DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
            break;
         }
         case CL_RW_THREAD: {
            DPRINTF_LAYER(COMMD_LAYER, "shutdown handle threads ...");
            ret_val = cl_commlib_delete_handle_threads(handle);
            if (ret_val != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "error shutting down handle threads %s", ocs::comm::error_text(ret_val));
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "shutdown handle threads OK");
            }

            /* all threads are down, deleteing condition variables */
            DPRINTF_LAYER(COMMD_LAYER, "shutdown handle write condition ...");
            ret_val = ocs::comm::ThreadCondition::destroy(&handle->write_condition);
            if (ret_val != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "error shutting down handle write condition %s",
                             ocs::comm::error_text(ret_val));
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "shutdown handle write condition OK");
            }

            DPRINTF_LAYER(COMMD_LAYER, "shutdown handle application read condition ...");
            ret_val = ocs::comm::ThreadCondition::destroy(&handle->app_condition);
            if (ret_val != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "error shutting down handle application read condition %s",
                             ocs::comm::error_text(ret_val));
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "shutdown handle application read condition OK");
            }

            DPRINTF_LAYER(COMMD_LAYER, "shutdown handle read condition ...");
            ret_val = ocs::comm::ThreadCondition::destroy(&handle->read_condition);
            if (ret_val != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "error shutting down handle read condition %s",
                             ocs::comm::error_text(ret_val));
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "shutdown handle read condition OK");
            }
            break;
         }
      }

      /* cleanup all connection list entries */
      connection_list_lock.lock();

      /* mark each connection to close */
      for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
         connection->connection_state = CL_CLOSING;
         connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
      }
      connection_list_lock.unlock();

      cl_connection_list_destroy_connections_to_close(handle);
      // the handle goes, and with it the messages of closed connections nobody took (CS-3627)
      ocs_comm_discard_parked_connections(handle);

      /* shutdown of service */
      if (handle->service_provider) {
         if (handle->service_handler != nullptr) {
            handle->service_handler->stop_listen();
         }
         ocs::comm::Connection::destroy(&(handle->service_handler));
      }

      // released in the order they always were; destroy() below would release them only after the mutexes
      handle->send_message_queue.reset();
      handle->received_message_queue.reset();
      handle->connection_list.reset();
      handle->local.reset();

      pthread_mutex_destroy(&handle->messages_ready_mutex);
      pthread_mutex_destroy(&handle->connection_list_mutex);
      handle->statistic.reset();

      if (handle->file_descriptor_list != nullptr && handle->file_descriptor_list->size() > 0) {
         DPRINTF_LAYER(COMMD_LAYER,
                       "The list was NOT empty. Unregister all external file descriptors before cleanup next time, "
                       "please");
      }
      handle->file_descriptor_list.reset();

      ocs::uti::destroy(handle);

      DRETURN(CL_RETVAL_OK);
   }

   DRETURN(ret_val);
}

/** @brief Create a connection object for this handle's framework
 * @param handle the handle
 * @param connection receives the new connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_setup_connection(cl_com_handle_t *handle, ocs::comm::Connection **connection) {
   int ret_val = CL_RETVAL_HANDLE_NOT_FOUND;
   if (handle != nullptr) {
      switch (handle->framework) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            ret_val = ocs::comm::TcpConnection::setup(handle,
                                                      connection,
                                                      handle->service_port,
                                                      handle->connect_port,
                                                      handle->data_flow_type,
                                                      handle->auto_close_mode,
                                                      handle->framework,
                                                      CL_CM_DF_BIN,
                                                      handle->tcp_connect_mode);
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
         DPRINTF_LAYER(COMMD_LAYER, "auto close mode is enabled");
         break;
      case CL_CM_AC_DISABLED:
         DPRINTF_LAYER(COMMD_LAYER, "auto close mode is disabled");
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unexpeced auto close mode");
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

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   DPRINTF_LAYER(COMMD_LAYER, "setting max. connection count to %d", (int) value);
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
 * The handle list is locked by a scoped guard while it is searched.
 *
 * @param component_name the name
 * @param component_id the id; 0 matches the first handle of that name
 * @return the handle, or nullptr
 */
cl_com_handle_t *cl_com_get_handle(const char *component_name, unsigned long component_id) {
   DENTER(COMMD_LAYER);
   cl_com_handle_t *ret_handle = nullptr;

   if (cl_com_handle_list == nullptr) {
      DRETURN(nullptr);
   }

   if (component_name == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "cl_com_get_handle() - parameter error");
      DRETURN(nullptr);
   }

   /* lock list */
   ocs::comm::HandleList::Lock handle_list_lock = cl_com_handle_list->lock();

   DPRINTF_LAYER(COMMD_LAYER, "try to find handle for %s", ocs::uti::or_null(component_name));
   if (component_id != 0) {
      DPRINTF_LAYER(COMMD_LAYER, "handle must have id %d", (int) component_id);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "ignoring component_id");
   }
   for (cl_com_handle_t *handle : cl_com_handle_list->handles(handle_list_lock)) {
      /* if component id is zero, we just search for the name */
      if (handle->local->comp_id == component_id || component_id == 0) {
         if (handle->local->comp_name == component_name) {
            if (ret_handle != nullptr) {
               DPRINTF_LAYER(COMMD_LAYER, "cl_com_get_handle() - found more than one handle");
            } else {
               ret_handle = handle;
            }
         }
      }
   }

   /* unlock list */
   handle_list_lock.unlock();

   if (ret_handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "cl_com_get_handle() - handle not found");
   }
   DRETURN(ret_handle);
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
 *
 * @note The alias file is read again on next use. The matching cache of CS-2680 remembers a host
 *       admitted by a host group matcher under the name the alias file produced: whoever calls this
 *       while host groups are in use **must** also invalidate the matching cache of every host group.
 */
int cl_com_set_alias_file(const char *alias_file) {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;

   if (alias_file == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list(); host_list != nullptr) {
      ocs::comm::HostList::Lock host_list_lock = host_list->lock();
      host_list->config(host_list_lock).host_alias_file = alias_file;
      host_list->set_alias_file_changed(true);
      DPRINTF_LAYER(COMMD_LAYER, "using host alias file: %s", ocs::uti::or_null(alias_file));
      ret_val = CL_RETVAL_OK;
   }

   DRETURN(ret_val);
}

/** @brief Pick the value of one cache time for cl_com_set_host_list_times()
 *
 * The environment variable of the daemon takes precedence: it is the way to change the time for
 * one daemon only. Without it, the requested value is used, or the current one if none was
 * requested.
 *
 * @param env_name  name of the environment variable for this time
 * @param requested the requested time in seconds, 0 for none
 * @param current   the time the list uses now
 * @return the time the list is to use
 */
static unsigned long ocs_host_list_pick_time(const char *env_name, const unsigned long requested,
                                            const unsigned long current) {
   if (ocs::uti::parse_ulong_prefix(getenv(env_name)) > 0) {
      return current;
   }
   if (requested > 0) {
      return requested;
   }
   return current;
}

/** @brief Set the times of the host name cache of the commlib
 *
 * The times are taken over together, and only if they fit together: each one is at most its
 * maximum (CL_HOST_LIST_MAX_*), and the life time is longer than the update time, which is longer
 * than the reresolve time. Otherwise the list keeps the times it has. A time whose environment
 * variable (SGE_COMMLIB_HOST_LIST_*) is set for the daemon keeps the value of the variable.
 * A time of 0 keeps the current one.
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
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;

   if (const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list(); host_list != nullptr) {
      ocs::comm::HostList::Lock host_list_lock = host_list->lock();
      ocs::comm::HostListConfig &config = host_list->config(host_list_lock);
      const unsigned long life_time = ocs_host_list_pick_time("SGE_COMMLIB_HOST_LIST_LIFE_TIME",
                                                             entry_life_time, config.entry_life_time);
      const unsigned long update_time = ocs_host_list_pick_time("SGE_COMMLIB_HOST_LIST_UPDATE_TIME",
                                                               entry_update_time, config.entry_update_time);
      const unsigned long reresolve_time = ocs_host_list_pick_time("SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME",
                                                                  entry_reresolve_time, config.entry_reresolve_time);
      if (life_time > CL_HOST_LIST_MAX_LIFE_TIME || update_time > CL_HOST_LIST_MAX_UPDATE_TIME ||
          reresolve_time > CL_HOST_LIST_MAX_RERESOLVE_TIME ||
          life_time <= update_time || update_time <= reresolve_time) {
         host_list_lock.unlock();
         DPRINTF_LAYER(COMMD_LAYER, "host list times do not fit together, keeping the current ones");
         DRETURN(CL_RETVAL_PARAMS);
      }
      config.entry_life_time = life_time;
      config.entry_update_time = update_time;
      config.entry_reresolve_time = reresolve_time;
      host_list_lock.unlock();
      DPRINTF_LAYER(COMMD_LAYER, "entry_life_time is %d", static_cast<int>(life_time));
      DPRINTF_LAYER(COMMD_LAYER, "entry_update_time is %d", static_cast<int>(update_time));
      DPRINTF_LAYER(COMMD_LAYER, "entry_reresolve_time is %d", static_cast<int>(reresolve_time));
      ret_val = CL_RETVAL_OK;
   }

   DRETURN(ret_val);
}

/** @brief Add one host alias
 * @param local_resolved_name the name this host really has
 * @param alias_name the name to accept for it as well
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_append_host_alias(char *local_resolved_name, char *alias_name) {
   int ret_val = CL_RETVAL_OK;

   if (local_resolved_name == nullptr || alias_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }
   if (!host_list->aliases().add(local_resolved_name, alias_name)) {
      DPRINTF_LAYER(COMMD_LAYER, "alias for host exists already: %s", ocs::uti::or_null(local_resolved_name));
      ret_val = CL_RETVAL_ALIAS_EXISTS;
   }
   if (ret_val == CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "added host alias:");
      DPRINTF_LAYER(COMMD_LAYER, "local resolved name: %s", ocs::uti::or_null(local_resolved_name));
      DPRINTF_LAYER(COMMD_LAYER, "aliased name       : %s", ocs::uti::or_null(alias_name));
   }
   return ret_val;
}

/** @brief Remove one host alias
 *
 * The first entry with exactly this alias is removed; the table takes its own mutex.
 *
 * @param alias_name the alias
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_host_alias(char *alias_name) {
   if (alias_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   const std::optional<ocs::comm::HostAlias> removed = host_list->aliases().remove_alias(alias_name);
   if (!removed) {
      return CL_RETVAL_UNKNOWN;
   }
   DPRINTF_LAYER(COMMD_LAYER, "removed host alias:");
   DPRINTF_LAYER(COMMD_LAYER, "local resolved name: %s", removed->resolved_name.c_str());
   DPRINTF_LAYER(COMMD_LAYER, "aliased name       : %s", removed->alias_name.c_str());
   return CL_RETVAL_OK;
}

/** @brief The lookup key of an endpoint given by its parts
 *
 * The key views the names and the buffer, so it must not outlive them; building it copies no name.
 *
 * @param buffer receives the index key
 * @param comp_host the resolved host name
 * @param comp_name the component name
 * @param comp_id the component id
 * @param addr the resolved address of the host
 * @return the key
 */
static ocs::comm::EndpointKey ocs_commlib_endpoint_key(ocs::comm::EndpointKeyBuffer &buffer, const char *comp_host,
                                                       const char *comp_name, const unsigned long comp_id,
                                                       const struct in_addr &addr) {
   return {comp_host, comp_name, comp_id, addr, ocs::comm::format_endpoint_key(buffer, addr, comp_name, comp_id)};
}

/** @brief Resolve the host of a component named by its parts, and build the lookup key of its endpoint
 *
 * Replaces the endpoint the `*_known_endpoint*_from_name()` functions made on the heap for one lookup: the key
 * views @p resolved_host, @p comp_name and @p buffer, so it is valid as long as they are.
 *
 * @param buffer receives the index key
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param[out] resolved_host receives the resolved host name, which the key views
 * @param[out] key receives the key
 * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for a missing name or a component name longer than
 *         ocs::comm::ENDPOINT_MAX_NAME_LENGTH, or the error of HostResolve::cached_by_name()
 */
static int ocs_commlib_resolve_endpoint_key(ocs::comm::EndpointKeyBuffer &buffer, const char *unresolved_comp_host,
                                            const char *comp_name, const unsigned long comp_id,
                                            std::string &resolved_host, ocs::comm::EndpointKey &key) {
   if (unresolved_comp_host == nullptr || comp_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   struct in_addr in_addr{};
   const int retval =
      ocs::comm::HostResolve::cached_by_name(unresolved_comp_host, &resolved_host, &in_addr, nullptr, nullptr);
   if (retval != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "could not resolve host %s", ocs::uti::or_null(unresolved_comp_host));
      return retval;
   }
   if (strlen(comp_name) > ocs::comm::ENDPOINT_MAX_NAME_LENGTH) {
      DPRINTF_LAYER(COMMD_LAYER, "max supported component name length is 256");
      return CL_RETVAL_PARAMS;
   }

   key = ocs_commlib_endpoint_key(buffer, resolved_host.c_str(), comp_name, comp_id, in_addr);
   return CL_RETVAL_OK;
}

/** @brief Record where a component can be reached
 * @param key the key of its endpoint
 * @param service_port the port it listens on
 * @param autoclose whether its connections may be closed to make room
 * @param is_static true for an entry that must not be forgotten again
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS before cl_com_setup_commlib()
 */
static int ocs_commlib_define_known_endpoint(const ocs::comm::EndpointKey &key, const int service_port,
                                             const cl_xml_connection_autoclose_t autoclose, const bool is_static) {
   ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list();
   if (endpoint_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   struct timeval now{};
   gettimeofday(&now, nullptr);
   endpoint_list->define(key, service_port, autoclose, is_static, now.tv_sec);
   return CL_RETVAL_OK;
}

/** @brief Forget a recorded endpoint
 * @param key the key of the endpoint
 * @return #CL_RETVAL_OK, #CL_RETVAL_UNKNOWN_ENDPOINT for an unknown or static endpoint, or #CL_RETVAL_PARAMS before
 *         cl_com_setup_commlib()
 */
static int ocs_commlib_undefine_known_endpoint(const ocs::comm::EndpointKey &key) {
   ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list();
   if (endpoint_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   // a static entry is not removed
   return endpoint_list->undefine(key) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN_ENDPOINT;
}

/** @brief The recorded autoclose mode of an endpoint
 * @param key the key of the endpoint
 * @param auto_close_mode receives the mode, #CL_CM_AC_UNDEFINED for an unknown endpoint
 * @return #CL_RETVAL_OK, #CL_RETVAL_UNKNOWN_ENDPOINT, or #CL_RETVAL_PARAMS for a nullptr @p auto_close_mode or
 *         before cl_com_setup_commlib()
 */
static int ocs_commlib_known_endpoint_autoclose_mode(const ocs::comm::EndpointKey &key,
                                                     cl_xml_connection_autoclose_t *auto_close_mode) {
   ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list();
   if (endpoint_list == nullptr || auto_close_mode == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   *auto_close_mode = CL_CM_AC_UNDEFINED;
   const std::optional<ocs::comm::EndpointEntry> entry = endpoint_list->find(key);
   if (!entry) {
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }
   DPRINTF_LAYER(COMMD_LAYER, "setting autoclose to: %d", entry->autoclose);
   *auto_close_mode = entry->autoclose;
   return CL_RETVAL_OK;
}

/** @brief The recorded port of an endpoint
 * @param key the key of the endpoint
 * @param service_port receives the port, 0 for an unknown endpoint
 * @return #CL_RETVAL_OK, #CL_RETVAL_UNKNOWN_ENDPOINT, or #CL_RETVAL_PARAMS for a nullptr @p service_port or before
 *         cl_com_setup_commlib()
 */
static int ocs_commlib_known_endpoint_port(const ocs::comm::EndpointKey &key, int *service_port) {
   ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list();
   if (endpoint_list == nullptr || service_port == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   *service_port = 0;
   const std::optional<ocs::comm::EndpointEntry> entry = endpoint_list->find(key);
   if (!entry) {
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }
   *service_port = entry->service_port;
   return CL_RETVAL_OK;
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
cl_com_append_known_endpoint_from_name(const char *unresolved_comp_host,
                                       const char *comp_name,
                                       const unsigned long comp_id,
                                       const int comp_port,
                                       const cl_xml_connection_autoclose_t autoclose,
                                       const bool is_static) {
   DENTER(COMMD_LAYER);
   ocs::comm::EndpointKeyBuffer buffer;
   std::string resolved_host;
   ocs::comm::EndpointKey key;
   const int retval =
      ocs_commlib_resolve_endpoint_key(buffer, unresolved_comp_host, comp_name, comp_id, resolved_host, key);
   if (retval != CL_RETVAL_OK) {
      DRETURN(retval);
   }
   DRETURN(ocs_commlib_define_known_endpoint(key, comp_port, autoclose, is_static));
}

/** @brief Record where a component can be reached
 * @param endpoint the endpoint
 * @param service_port the port it listens on
 * @param autoclose whether its connections may be closed to make room
 * @param is_static true for an entry that must not be forgotten again
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS for a nullptr endpoint or before cl_com_setup_commlib()
 */
int cl_com_append_known_endpoint(cl_com_endpoint_t *endpoint, const int service_port,
                                 const cl_xml_connection_autoclose_t autoclose, const bool is_static) {
   if (endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return ocs_commlib_define_known_endpoint(*endpoint, service_port, autoclose, is_static);
}

/** @brief Forget a recorded endpoint
 * @param endpoint the endpoint
 * @return #CL_RETVAL_OK, #CL_RETVAL_UNKNOWN_ENDPOINT for an unknown or static endpoint, or #CL_RETVAL_PARAMS for a
 *         nullptr endpoint or before cl_com_setup_commlib()
 */
int cl_com_remove_known_endpoint(cl_com_endpoint_t *endpoint) {
   if (endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return ocs_commlib_undefine_known_endpoint(*endpoint);
}

/** @brief The recorded autoclose mode of an endpoint
 * @param endpoint the endpoint
 * @param auto_close_mode receives the mode
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_get_known_endpoint_autoclose_mode(cl_com_endpoint_t *endpoint, cl_xml_connection_autoclose_t *auto_close_mode) {
   if (endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return ocs_commlib_known_endpoint_autoclose_mode(*endpoint, auto_close_mode);
}

/** @brief The recorded port of an endpoint
 * @param endpoint the endpoint
 * @param service_port receives the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_known_endpoint_port(cl_com_endpoint_t *endpoint, int *service_port) {
   if (endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return ocs_commlib_known_endpoint_port(*endpoint, service_port);
}

/** @brief Forget a recorded endpoint, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_remove_known_endpoint_from_name(const char *unresolved_comp_host, const char *comp_name,
                                           const unsigned long comp_id) {
   DENTER(COMMD_LAYER);
   ocs::comm::EndpointKeyBuffer buffer;
   std::string resolved_host;
   ocs::comm::EndpointKey key;
   const int retval =
      ocs_commlib_resolve_endpoint_key(buffer, unresolved_comp_host, comp_name, comp_id, resolved_host, key);
   if (retval != CL_RETVAL_OK) {
      DRETURN(retval);
   }
   DRETURN(ocs_commlib_undefine_known_endpoint(key));
}

/** @brief The recorded autoclose mode of a component, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param auto_close_mode receives the mode
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_known_endpoint_autoclose_mode_from_name(const char *unresolved_comp_host, const char *comp_name,
                                                       const unsigned long comp_id,
                                                       cl_xml_connection_autoclose_t *auto_close_mode) {
   ocs::comm::EndpointKeyBuffer buffer;
   std::string resolved_host;
   ocs::comm::EndpointKey key;
   const int retval =
      ocs_commlib_resolve_endpoint_key(buffer, unresolved_comp_host, comp_name, comp_id, resolved_host, key);
   if (retval != CL_RETVAL_OK) {
      return retval;
   }
   return ocs_commlib_known_endpoint_autoclose_mode(key, auto_close_mode);
}

/** @brief The recorded port of a component, naming it by parts
 * @param unresolved_comp_host host of the endpoint, as written by the caller
 * @param comp_name name of the endpoint's component
 * @param comp_id id of the endpoint's component
 * @param service_port receives the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_get_known_endpoint_port_from_name(const char *unresolved_comp_host, const char *comp_name,
                                             const unsigned long comp_id, int *service_port) {
   ocs::comm::EndpointKeyBuffer buffer;
   std::string resolved_host;
   ocs::comm::EndpointKey key;
   const int retval =
      ocs_commlib_resolve_endpoint_key(buffer, unresolved_comp_host, comp_name, comp_id, resolved_host, key);
   if (retval != CL_RETVAL_OK) {
      return retval;
   }
   return ocs_commlib_known_endpoint_port(key, service_port);
}

/** @brief The descriptors this handle is using
 *
 * cl_com_handle_list_mutex, the handle list and the connection list are held by scoped guards while the
 * descriptors are collected.
 *
 * @param handle the handle
 * @param fds receives the descriptors, replacing what it held; empty when there are none
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_UNKNOWN when the handle uses no descriptor, else a `CL_RETVAL_*`
 *         code
 */
int cl_com_set_handle_fds(cl_com_handle_t *handle, std::vector<int> *fds) {
   DENTER(COMMD_LAYER);
   int fd = -1;
   int handle_fd = -1;
   int ret_val = CL_RETVAL_UNKNOWN;

   if (handle == nullptr || fds == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   fds->clear();

   /* lock handle list mutex */
   ocs::uti::ScopedMutex handle_list_mutex_lock("cl_com_handle_list_mutex", &cl_com_handle_list_mutex);

   if (cl_com_handle_list == nullptr) {
      handle_list_mutex_lock.unlock();
      DPRINTF_LAYER(COMMD_LAYER, "cl_com_setup_commlib() not called");
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* first lock handle list */
   ocs::comm::HandleList::Lock handle_list_lock = cl_com_handle_list->lock();

   // the framework writes the descriptor even when it reports an error, so only a successful call counts
   bool have_service_fd = false;
   if (handle->service_handler != nullptr) {
      if (handle->service_handler->get_fd(&handle_fd) == CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "service handle port: %d", handle_fd);
         have_service_fd = true;
         ret_val = CL_RETVAL_OK;
      }
   }

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

   fds->reserve((have_service_fd ? 1 : 0) + handle->connection_list->size(connection_list_lock));

   if (have_service_fd) {
      DPRINTF_LAYER(COMMD_LAYER, "adding service handle port fd: %d", handle_fd);
      fds->push_back(handle_fd);
   }

   for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
      if (connection->get_fd(&fd) == CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "adding fd for connection: %d", fd);
         fds->push_back(fd);
         ret_val = CL_RETVAL_OK;
      }
   }
   connection_list_lock.unlock();
   handle_list_lock.unlock();
   handle_list_mutex_lock.unlock();

   if (fds->empty()) {
      ret_val = CL_RETVAL_UNKNOWN;
   }

   DRETURN(ret_val);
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
      DPRINTF_LAYER(COMMD_LAYER, "no service running");
      *port = -1;
      return CL_RETVAL_UNKNOWN;
   }

   if (handle->service_handler == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no service handler found");
      *port = -1;
      return CL_RETVAL_UNKNOWN;
   }

   return handle->service_handler->get_service_port(port);
}

/** @brief How long a synchronous receive waits
 * @param handle the handle
 * @param timeout seconds
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_synchron_receive_timeout(cl_com_handle_t *handle, int timeout) {
   if (handle == nullptr || timeout <= 0) {
      DPRINTF_LAYER(COMMD_LAYER, "error setting synchron receive timeout");
      return CL_RETVAL_PARAMS;
   }
   DPRINTF_LAYER(COMMD_LAYER, "setting synchron receive timeout to %d", (int) timeout);
   handle->synchron_receive_timeout = timeout;
   return CL_RETVAL_OK;
}

/**
 * @brief Let the shutdown of a handle wait for the close response messages (CCRM) even when
 *        timeouts are ignored, e.g. after SIGTERM.
 *
 * Only connections which were opened by this handle are waited for, at most
 * CL_DEFINE_CCM_WRITE_IGNORED_TIMEOUTS seconds. Connections from clients of the handle are
 * closed as soon as their CCM is written, so a client which is slow to answer cannot delay the
 * shutdown. Waiting for the CCRM makes sure that the peer has processed the CCM, and the socket
 * is read until then, so the close cannot end in a reset because of unread data.
 *
 * @param handle the commlib handle
 * @param wait true to wait for the CCRM, false (the default) to wait only until the CCM is written
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS if handle is nullptr
 */
int cl_com_set_wait_for_ccrm_ignored_timeouts(cl_com_handle_t *handle, bool wait) {
   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   handle->wait_for_ccrm_ignored_timeouts = wait;
   return CL_RETVAL_OK;
}

/**
 * @brief Check whether the close handshake of a connection still has to be waited for when
 *        timeouts are ignored.
 *
 * This is the case while the connection close message (CCM) is queued, but not yet written
 * (sub state CL_COM_SENDING_CCM), and, if the handle waits for the CCRM (see
 * cl_com_set_wait_for_ccrm_ignored_timeouts()), while a connection opened by the handle waits
 * for the close response message (sub state CL_COM_WAIT_FOR_CCRM).
 *
 * @param handle the commlib handle of the connection
 * @param connection a connected message connection
 * @return true if the close handshake of the connection still has to be waited for
 */
bool cl_com_close_handshake_pending(const cl_com_handle_t *handle,
                                    const ocs::comm::Connection *connection) {
   if (connection->connection_sub_state == CL_COM_SENDING_CCM) {
      return true;
   }
   return handle->wait_for_ccrm_ignored_timeouts && connection->was_opened &&
          connection->connection_sub_state == CL_COM_WAIT_FOR_CCRM;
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
   DENTER(COMMD_LAYER);

   cl_commlib_check_callback_functions();

   if (handle != nullptr) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            DRETURN(cl_com_trigger(handle, synchron));
         case CL_RW_THREAD: {
            int ret_val = CL_RETVAL_OK;
            /* application has nothing to do, wait for next message */
            ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
            if (handle->messages_ready_for_read == 0 && synchron == 1) {
               DPRINTF_LAYER(COMMD_LAYER, "NO MESSAGES to READ, WAITING ...");
               messages_ready_lock.unlock();
               ret_val = handle->app_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
            } else {
               messages_ready_lock.unlock();
            }
            if (ret_val != CL_RETVAL_OK) {
               DRETURN(ret_val);
            }
            DRETURN(CL_RETVAL_THREADS_ENABLED);
         }
      }
   }
   DRETURN(CL_RETVAL_PARAMS);
}

/**
 * @brief Call the callback functions of the external file descriptors that are ready
 *
 * The callbacks run under the mutex of the file descriptor list (see ocs::comm::FdList::dispatch()); a descriptor
 * whose callback fails is unregistered. The application condition is triggered once after a callback wrote.
 *
 * @param handle the handle the descriptors belong to
 * @param mode which readiness counts: reading, writing or both
 * @return true if at least one callback was called successfully
 */
static bool cl_com_trigger_external_fds(cl_com_handle_t *handle, cl_select_method_t mode) {
   if (handle->file_descriptor_list == nullptr) {
      return false;
   }
   bool written = false;
   const bool retval = handle->file_descriptor_list->dispatch(mode, written);
   if (written) {
      if (handle->app_condition != nullptr) {
         handle->app_condition->trigger(true);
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
   struct timeval now;
   int retval = CL_RETVAL_OK;
   bool ignore_timeouts = false;

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no handle specified");
      return CL_RETVAL_PARAMS;
   }

   /* when threads enabled: this is done by cl_com_trigger_thread() - OK */
   ocs::comm::HostResolve::refresh(cl_com_get_host_list().get());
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
      cl_commlib_calculate_statistic(handle, false, nullptr); /* do not force update */
      cl_commlib_handle_debug_clients(handle);
      cl_commlib_app_message_queue_cleanup(handle); /* do message queue cleanup only every second */
   }

   /* check number of connections */
   cl_commlib_check_connection_count(handle);

   /* do virtual select */
   {
      // the arrays are released right after the poll, as before
      ocs::comm::ConnectionPoll connection_poll;
      if (synchron == 1) {
         retval = connection_poll.wait(handle, handle->select_sec_timeout, handle->select_usec_timeout,
                                       CL_RW_SELECT);
      } else {
         retval = connection_poll.wait(handle, 0, 0, CL_RW_SELECT);
      }
   }

   ignore_timeouts = cl_com_get_ignore_timeouts_flag();

   /* read / write messages */
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

   for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {

      if (connection->connection_state == CL_DISCONNECTED) {
         /* open connection if there are messages to send */
         if (connection->send_message_list->size() > 0) {
            DPRINTF_LAYER(COMMD_LAYER, "setting connection state to CL_OPENING");
            connection->connection_state = CL_OPENING;
         }
      }

      if (connection->connection_state == CL_OPENING) {
         int return_value;
         /* trigger connect */

         if (connection->data_read_flag == CL_COM_DATA_READY ||
             (connection->fd_ready_for_write == CL_COM_DATA_READY &&
              connection->data_write_flag == CL_COM_DATA_READY)) {

            return_value = connection->open(handle->open_connection_timeout, nullptr, nullptr);

            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts || return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                  DPRINTF_LAYER(COMMD_LAYER, "could not open connection: %s", ocs::comm::error_text(return_value));
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         } else {
            /* check timeouts */
            if (connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->read_buffer_timeout_time || ignore_timeouts) {
                  DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection opening");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->write_buffer_timeout_time || ignore_timeouts) {
                  DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection opening");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (connection->connection_state == CL_ACCEPTING) {
         int return_value;
         if (connection->data_read_flag == CL_COM_DATA_READY ||
             (connection->fd_ready_for_write == CL_COM_DATA_READY &&
              connection->data_write_flag == CL_COM_DATA_READY)) {

            return_value = connection->complete_accept(handle->open_connection_timeout);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  DPRINTF_LAYER(COMMD_LAYER, "connection accept error: %s", ocs::comm::error_text(return_value));
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            } else {
               connection->connection_state = CL_CONNECTING;
               connection->connection_sub_state = CL_COM_READ_INIT;
               connection->data_read_flag = CL_COM_DATA_NOT_READY;
            }
         } else {
            /* check timeouts */
            if (connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->read_buffer_timeout_time) {
                  DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->write_buffer_timeout_time) {
                  DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (connection->connection_state == CL_CONNECTING) {
         int return_value;
         if (connection->data_read_flag == CL_COM_DATA_READY ||
             (connection->fd_ready_for_write == CL_COM_DATA_READY &&
              connection->data_write_flag == CL_COM_DATA_READY)) {
            return_value = connection->complete_request(*handle->connection_list, connection_list_lock,
                                                        handle->open_connection_timeout, CL_RW_SELECT);
            if (return_value != CL_RETVAL_OK) {
               if (ignore_timeouts ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  DPRINTF_LAYER(COMMD_LAYER, "connection establish error: %s", ocs::comm::error_text(return_value));
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (connection->connection_state == CL_CONNECTED) {
               cl_commlib_finish_request_completeness(connection);
               /* connection is now in connect state, do select before next reading */
               connection->data_read_flag = CL_COM_DATA_NOT_READY;
            }
         } else {
            /* check timeouts */
            if (connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->read_buffer_timeout_time ||
                   ignore_timeouts) {
                  DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection completion");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->write_buffer_timeout_time ||
                   ignore_timeouts) {
                  DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection completion");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
      }

      if (connection->connection_state == CL_CONNECTED) {
         /* check ack timeouts */
         int return_value = cl_commlib_handle_connection_ack_timeouts(connection);

         if (connection->data_read_flag == CL_COM_DATA_READY &&
             connection->connection_sub_state != CL_COM_DONE) {
            return_value = cl_commlib_handle_connection_read(connection, connection_list_lock);
            if (return_value != CL_RETVAL_OK) {
               // a partly read message does not close a connection whose close handshake is
               // pending, see cl_com_close_handshake_pending(), it is closed after its close
               // time
               if ((ignore_timeouts && !cl_com_close_handshake_pending(handle, connection)) ||
                   (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  DPRINTF_LAYER(COMMD_LAYER, "read from connection: setting close flag! Reason: %s",
                                ocs::comm::error_text(return_value));
                  std::string error_text;
                  ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                           connection->remote->comp_host.c_str(),
                                           connection->remote->comp_name.c_str(),
                                           connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, return_value, error_text.c_str());
               }
            }
         } else {
            /* check timeouts */
            if (connection->read_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->read_buffer_timeout_time) {
                  DPRINTF_LAYER(COMMD_LAYER, "connection read timeout");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
            if (connection->connection_sub_state == CL_COM_DONE &&
                connection->data_read_flag == CL_COM_DATA_READY) {
               DPRINTF_LAYER(COMMD_LAYER, "connection_sub_state is CL_COM_DONE - will not read from: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
            }
         }
         cl_com_handle_ccm_process(connection);
      }

      if (connection->connection_state == CL_CONNECTED) {
         int return_value = CL_RETVAL_OK;
         if (connection->fd_ready_for_write == CL_COM_DATA_READY &&
             connection->data_write_flag == CL_COM_DATA_READY &&
             connection->connection_sub_state != CL_COM_DONE) {
            return_value = cl_commlib_handle_connection_write(connection);
            if (return_value != CL_RETVAL_OK) {
               // a partly written message does not close a connection whose close handshake is
               // pending, see cl_com_close_handshake_pending(), it is closed after its close
               // time
               if ((ignore_timeouts && !cl_com_close_handshake_pending(handle, connection)) ||
                   (return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                    return_value != CL_RETVAL_SELECT_ERROR)) {
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  DPRINTF_LAYER(COMMD_LAYER, "write to connection: setting close flag! Reason: %s",
                                ocs::comm::error_text(return_value));
                  std::string error_text;
                  ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                           connection->remote->comp_host.c_str(),
                                           connection->remote->comp_name.c_str(),
                                           connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, return_value, error_text.c_str());
               }
            }
         } else {
            /* check timeouts */
            if (connection->write_buffer_timeout_time != 0) {
               if (now.tv_sec >= connection->write_buffer_timeout_time) {
                  DPRINTF_LAYER(COMMD_LAYER, "write timeout for connected endpoint");
                  std::string error_text;
                  ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                           connection->remote->comp_host.c_str(),
                                           connection->remote->comp_name.c_str(),
                                           connection->remote->comp_id);
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SEND_TIMEOUT, error_text.c_str());
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               }
            }
         }
         cl_com_handle_ccm_process(connection);
      }
   }

   /* now take list entry and add it at the end if there are more connections */
   /* this must be done in order to NOT prefer the first connection in list */
   handle->connection_list->rotate(connection_list_lock);

   connection_list_lock.unlock();

   /* look for read/write_ready external file descriptors and call their callback functions */
   cl_com_trigger_external_fds(handle, CL_RW_SELECT);

   /* when threads enabled: this is done by cl_com_handle_service_thread() */
   if (handle->service_provider &&
       handle->service_handler->data_read_flag == CL_COM_DATA_READY) {

      /* new connection requests */
      ocs::comm::Connection *new_con = nullptr;
      handle->service_handler->accept(&new_con);

      if (new_con != nullptr) {
         handle->statistic->new_connections = handle->statistic->new_connections + 1;
         new_con->handler = handle->service_handler->handler;
         DPRINTF_LAYER(COMMD_LAYER, "adding new client");
         new_con->read_buffer_timeout_time = now.tv_sec + handle->open_connection_timeout;
         connection_list_lock.lock();
         const int append_ret = handle->connection_list->append(connection_list_lock, new_con);
         connection_list_lock.unlock();
         if (append_ret != CL_RETVAL_OK) {
            // not in the list, so nothing else closes the accepted connection (CS-3347)
            DPRINTF_LAYER(COMMD_LAYER, "can't add new client connection into connection list: %s",
                          ocs::comm::error_text(append_ret));
            ocs::comm::Connection::destroy(&new_con);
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
 * @param connection_list_lock the caller's guard of the connection list of the handler, which holds it
 * @return CL_RETVAL_OK, CL_RETVAL_UNCOMPLETE_READ if the message is not complete yet, CL_RETVAL_MALLOC if the
 *         payload is empty or its memory cannot be had (the caller closes the connection), else a `CL_RETVAL_*`
 *         code
 */
static int cl_commlib_handle_connection_read(ocs::comm::Connection *connection,
                                             const ocs::comm::ConnectionList::Lock &connection_list_lock) {
   cl_com_message_t *message = nullptr;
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

      if (connection->remote != nullptr && connection->remote->comp_name == CL_COM_DEBUG_CLIENT_NAME) {
         is_debug_client = true;
      }

      if (is_debug_client) {
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
         return_value = connection->read(&(connection->data_read_buffer[connection->data_read_buffer_pos]),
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
                  if (strcmp("set tag ALL", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_ALL;
                     changed_mode = true;
                  } else if (strcmp("set tag MSG", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_MSG;
                     changed_mode = true;
                  } else if (strcmp("set tag APP", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_APP;
                     changed_mode = true;
                  } else if (strcmp("set dump OFF", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_dump_flag = false;
                  } else if (strcmp("set dump ON", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_dump_flag = true;
                  } else if (strcmp("set debug OFF", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 0;
                     changed_mode = true;
                  } else if (strcmp("set debug ERROR", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 1;
                     changed_mode = true;
                  } else if (strcmp("set debug WARNING", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 2;
                     changed_mode = true;
                  } else if (strcmp("set debug INFO", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 3;
                     changed_mode = true;
                  } else if (strcmp("set debug DEBUG", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 4;
                     changed_mode = true;
                  } else if (strcmp("set debug DPRINTF", (char *) connection->data_read_buffer.get()) == 0) {
                     connection->handler->debug_client_setup->dc_app_log_level = 5;
                     changed_mode = true;
                  }

                  if (changed_mode) {
                     switch (connection->handler->debug_client_setup->dc_mode) {
                        case CL_DEBUG_CLIENT_MSG:
                        case CL_DEBUG_CLIENT_OFF:
                           cl_com_default_application_debug_client_callback(
                              0, connection->handler->debug_client_setup->dc_app_log_level);
                           break;
                        case CL_DEBUG_CLIENT_ALL:
                        case CL_DEBUG_CLIENT_APP:
                           cl_com_default_application_debug_client_callback(
                              1, connection->handler->debug_client_setup->dc_app_log_level);
                           break;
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
         if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
            cl_com_append_known_endpoint(connection->remote.get(), connect_port, connection->auto_close_type, false);
         }
         gettimeofday(&connection->last_transfer_time, nullptr);   /* set receive time */
         connection->statistic->bytes_received = connection->statistic->bytes_received + size;
         connection->statistic->real_bytes_received = connection->statistic->real_bytes_received + size;
         return return_value;
      } else {
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;

         return_value = connection->read(connection->data_read_buffer.get(), connection->data_buffer_size, &size);

         connection->read_buffer_timeout_time = 0;

         if (return_value != CL_RETVAL_OK && return_value != CL_RETVAL_UNCOMPLETE_READ) {
            return return_value;
         }

         return_value = cl_com_create_message(&message);
         if (return_value != CL_RETVAL_OK) {
            return return_value;
         }

         DPRINTF_LAYER(COMMD_LAYER, "received stream message from: %s", connection->remote->comp_host.c_str());
         message->message_state = CL_MS_READY;         /* set message state */
         message->message_mat = CL_MIH_MAT_NAK;      /* no acknoledge for stream messages */
         message->message_length = size;                    /* set message size */
         gettimeofday(&message->message_receive_time, nullptr);   /* set receive time */

         /* Touch endpoint, he is still active */
         if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
            cl_com_append_known_endpoint(connection->remote.get(), connect_port, connection->auto_close_type, false);
         }

         /* set last transfer time of connection */
         memcpy(&connection->last_transfer_time, &message->message_receive_time, sizeof(struct timeval));

         // a zero length read is refused as before, when a 0 byte allocation returned nullptr; out of memory closes
         // the connection like every receive payload (CS-3262)
         if (size == 0 || ocs_cl_com_resize_peer_sized(message->payload, size) != CL_RETVAL_OK) {
            cl_com_free_message(&message);
            return CL_RETVAL_MALLOC;
         }
         memcpy(message->payload.data(), connection->data_read_buffer.get(), size);
         {
            const ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
            cl_message_list_append_receive(connection, received_list_lock, message);
         }
         return_value = CL_RETVAL_OK;
         if (connection->handler != nullptr) {
            cl_com_handle_t *handle = connection->handler;
            /* increase counter for ready messages */
            ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
            {
               const ocs::comm::ReceivedMessageQueue::Lock received_queue_lock =
                  handle->received_message_queue->lock();
               handle->received_message_queue->push(received_queue_lock, connection);
            }
            // counted after the entry is queued, so that a failing push leaves the counter right
            handle->messages_ready_for_read = handle->messages_ready_for_read + 1;
            messages_ready_lock.unlock();

            if (handle->app_condition != nullptr) {
               handle->app_condition->trigger(true);
            }

         }
         connection->statistic->bytes_received = connection->statistic->bytes_received + size;
         connection->statistic->real_bytes_received = connection->statistic->real_bytes_received + size;
         return return_value;
      }
   } else if (connection->data_flow_type == CL_CM_CT_MESSAGE) {

      // lock order: messages ready mutex, received message queue, received message list (see @ref commlib_lock_order)

      const bool has_handler = connection->handler != nullptr;
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex",
                                                has_handler ? &connection->handler->messages_ready_mutex : nullptr,
                                                has_handler);
      ocs::comm::ReceivedMessageQueue::Lock received_queue_lock =
         has_handler ? connection->handler->received_message_queue->lock() : ocs::comm::ReceivedMessageQueue::Lock{};
      ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();

      /* try to find actual message */
      message = connection->received_message_list->last(received_list_lock);
      if (message != nullptr &&
          (message->message_state == CL_MS_READY || message->message_state == CL_MS_PROTOCOL)) {
         message = nullptr; /* already read, create new message */
      }

      if (message == nullptr) {
         /* create a new message */
         return_value = cl_com_create_message(&message);
         if (return_value != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (has_handler) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            DPRINTF_LAYER(COMMD_LAYER, "error creating new empty read message");
            return return_value;
         }
         message->message_state = CL_MS_INIT_RCV;
         cl_message_list_append_receive(connection, received_list_lock, message);
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "continue previous read for message ...");
      }

      if (message->message_state == CL_MS_INIT_RCV) {

         DPRINTF_LAYER(COMMD_LAYER, "CL_MS_INIT_RCV");
         connection->data_read_buffer_pos = 0;
         connection->data_read_buffer_processed = 0;
         connection->read_gmsh_header->dl = 0;
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
         message->message_rcv_pointer = 0;
         message->message_state = CL_MS_RCV_GMSH;
      }

      if (message->message_state == CL_MS_RCV_GMSH) {
         DPRINTF_LAYER(COMMD_LAYER, "CL_MS_RCV_GMSH");
         size = 0;
         return_value = connection->read_gmsh(&size);
         if (return_value != CL_RETVAL_OK) {
            /* header is not complete, try later */
            received_list_lock.unlock();
            if (has_handler) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            DPRINTF_LAYER(COMMD_LAYER, "cl_com_read_GMSH returned %s", ocs::comm::error_text(return_value));

            /* recalculate timeout when some data was received */
            if (size > 0) {
               gettimeofday(&now, nullptr);
               connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
               DPRINTF_LAYER(COMMD_LAYER, "recalculate read buffer timeout time (CL_MS_RCV_GMSH)");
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
         ocs::comm::MessageInfoHeader mih_message;   // a stack value: no allocation per received message
         DPRINTF_LAYER(COMMD_LAYER, "CL_MS_RCV_MIH");
         size = connection->read_gmsh_header->dl -
                (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
         if ((size + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            DPRINTF_LAYER(COMMD_LAYER, "stream buffer to small");
            // the guards release the three locks here, the raw calls returned with all of them held
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         if (size > 0) {
            unsigned long data_read = 0;
            return_value = connection->read(&(connection->data_read_buffer[(connection->data_read_buffer_pos)]),
                                            size, &data_read);

            connection->data_read_buffer_pos = connection->data_read_buffer_pos + data_read;
            if (return_value != CL_RETVAL_OK) {
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               DPRINTF_LAYER(COMMD_LAYER, "cl_com_read returned: %s", ocs::comm::error_text(return_value));

               /* recalculate timeout when some data was received */
               if (data_read > 0) {
                  gettimeofday(&now, nullptr);
                  connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
                  DPRINTF_LAYER(COMMD_LAYER, "recalculate read buffer timeout time (CL_MS_RCV_MIH)");
               }
               return return_value;
            }
         }
         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
         return_value = mih_message.parse(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                                          connection->read_gmsh_header->dl);

         if (return_value != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (has_handler) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            DPRINTF_LAYER(COMMD_LAYER, "MIH parse returned %s", ocs::comm::error_text(return_value));
            return return_value;
         }

         /* TODO: check version */
         message->message_id = mih_message.mid;
         message->message_length = mih_message.dl;
         message->message_df = mih_message.df;
         message->message_mat = mih_message.mat;
         message->message_tag = mih_message.tag;
         message->message_response_id = mih_message.rid;
         // A zero length payload is refused as before, when a 0 byte allocation returned nullptr; no sender makes one.
         // The size is the one the peer announced (up to ocs::comm::MAX_MESSAGE_LENGTH): out of memory closes this
         // connection instead of ending the daemon (CS-3262). The message stays in the received list in state
         // CL_MS_RCV_MIH with an empty payload and is freed when the connection is closed.
         if (message->message_length == 0 ||
             ocs_cl_com_resize_peer_sized(message->payload, message->message_length) != CL_RETVAL_OK) {
            received_list_lock.unlock();
            if (has_handler) {
               received_queue_lock.unlock();
               messages_ready_lock.unlock();
            }
            return CL_RETVAL_MALLOC;
         }
         message->message_state = CL_MS_RCV;
      }

      if (message->message_state == CL_MS_RCV) {
         DPRINTF_LAYER(COMMD_LAYER, "CL_MS_RCV");

         size = 0;
         /* is message already complete received ? */
         if (message->message_rcv_pointer < message->message_length) {
            return_value = connection->read(reinterpret_cast<cl_byte_t *>(message->payload.data()) +
                                            message->message_rcv_pointer,
                                            message->message_length - message->message_rcv_pointer,
                                            &size);
            message->message_rcv_pointer = message->message_rcv_pointer + size;
            if (return_value != CL_RETVAL_OK) {
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               DPRINTF_LAYER(COMMD_LAYER, "cl_com_read returned: %s", ocs::comm::error_text(return_value));

               /* recalculate timeout when some data was received */
               if (size > 0) {
                  gettimeofday(&now, nullptr);
                  connection->read_buffer_timeout_time = now.tv_sec + connection->handler->read_timeout;
                  DPRINTF_LAYER(COMMD_LAYER, "recalculate read buffer timeout time (CL_MS_RCV)");
               }

               return return_value;
            }
         }

         DPRINTF_LAYER(COMMD_LAYER, "received message from: \"%s/%s/%d\"", connection->remote->comp_host.c_str(),
                       connection->remote->comp_name.c_str(), (int) connection->remote->comp_id);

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
            if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
               return_value = cl_com_append_known_endpoint(connection->remote.get(), connect_port,
                                                           connection->auto_close_type, false);
            }
         }

         switch (message->message_df) {
            case CL_MIH_DF_BIN:
               DPRINTF_LAYER(COMMD_LAYER, "received binary message");
               message->message_state = CL_MS_READY;

               connection->add_debug_message(nullptr, message);
               /* we have a new message for the read queue */
               new_message_for_queue = true;
               break;
            case CL_MIH_DF_XML:
               DPRINTF_LAYER(COMMD_LAYER, "received XML message");
               message->message_state = CL_MS_READY;

               connection->add_debug_message(nullptr, message);
               /* we have a new message for the read queue */
               new_message_for_queue = true;
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, "received protocol message: %s",
                             ocs::comm::mih_data_format_name(message->message_df));
               message->message_state = CL_MS_PROTOCOL;
               break;
         }
      }

#ifdef CL_DO_SEND_ACK_AT_COMMLIB_LAYER
      /* send a message acknowledge when message arives at commlib layer */
      if (message->message_state == CL_MS_READY) {
         /* send acknowledge for CL_MIH_MAT_ACK type (application removed message from buffer) */
         if (message->message_mat == CL_MIH_MAT_ACK) {
            connection->send_ack_message(message);
         }
      }
#endif /* CL_DO_SEND_ACK_AT_COMMLIB_LAYER */

      if (message->message_state == CL_MS_PROTOCOL) {
         cl_com_message_t *sent_message = nullptr;
         unsigned long run_time = 0;

         switch (message->message_df) {
            case CL_MIH_DF_SIM: {
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }

               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               connection->add_debug_message(nullptr, message);

               // the SIM carries nothing but its version, it is parsed to check its form
               ocs::comm::StatusInfoRequest sim_message;
               return_value = sim_message.parse(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                message->payload.size());
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               DPRINTF_LAYER(COMMD_LAYER, "received SIM message");

               if (connection->handler != nullptr) {
                  cl_com_handle_t *handle = connection->handler;
                  const char *application_info = "not available";

                  /* we force a statistic update for qping client; sge_shadowd and a second sge_qmaster need the
                   * current status and info as well, they evaluate the startup progress of a starting qmaster
                   * (CS-3623); other components get the status of the last update and no info, as before */
                  if (connection->remote != nullptr) {
                     if (connection->remote->comp_name == "qping" || connection->remote->comp_name == "shadowd" ||
                         connection->remote->comp_name == "qmaster") {
                        cl_commlib_calculate_statistic(handle, true, &connection_list_lock);
                        if (!handle->statistic->application_info.empty()) {
                           application_info = handle->statistic->application_info.c_str();
                        }
                     }
                  }

                  gettimeofday(&now, nullptr);
                  run_time = (unsigned long) now.tv_sec - handle->start_time.tv_sec;


                  connection->send_sirm_message(message,
                                                (unsigned long) handle->start_time.tv_sec,
                                                run_time,
                                                handle->statistic->unread_message_count,
                                                handle->statistic->unsend_message_count,
                                                handle->statistic->nr_of_connections,
                                                handle->statistic->application_status,
                                                application_info);
               } else {
                  connection->send_sirm_message(message, 0, 0, 0, 0, 0, 0, "get status info error");
               }
               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_SIRM: {
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               connection->add_debug_message(nullptr, message);

               // allocated once and parsed into, it is handed on to the SIM message it answers
               auto sirm_message = std::make_unique<ocs::comm::StatusInfo>();
               return_value = sirm_message->parse(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                  message->payload.size());
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               DPRINTF_LAYER(COMMD_LAYER, "received SIRM message for sent SIM message with id: %d",
                             (int) sirm_message->mid);

               /* set sirm flag for sent SIM message with ack id from sirm */
               ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
               // only the message the SIRM answers; before CS-3262 an unknown id hit the last message of the list
               sent_message = ocs_commlib_find_sent_message(connection, send_list_lock, sirm_message->mid);
               if (sent_message == nullptr) {
                  DPRINTF_LAYER(COMMD_LAYER, "got SIRM message for unexpected message id %d", (int) sirm_message->mid);
                  sirm_message.reset();
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "got SIRM message for SIM message id %d", (int) sirm_message->mid);
                  sent_message->message_sirm = std::move(sirm_message);
               }
               send_list_lock.unlock();

               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_AM: {
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               connection->add_debug_message(nullptr, message);

               ocs::comm::AckMessage ack_message;
               return_value = ack_message.parse(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                message->payload.size());
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               DPRINTF_LAYER(COMMD_LAYER, "received ACK message. Id of ACK message: %d", (int) message->message_id);

               /* set ack flag for sent message with ack id from send_message_list */
               ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
               // only the message the ACK answers; before CS-3262 an unknown id hit the last message of the list
               sent_message = ocs_commlib_find_sent_message(connection, send_list_lock, ack_message.mid);
               if (sent_message == nullptr) {
                  DPRINTF_LAYER(COMMD_LAYER, "got ACK message for unexpected message id %d", (int) ack_message.mid);
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "got ACK message for message id %d", (int) ack_message.mid);
                  sent_message->message_ack_flag = 1;
               }
               send_list_lock.unlock();


               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_CCM: {
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }
               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               connection->add_debug_message(nullptr, message);

               // the CCM carries nothing but its version, it is parsed to check its form
               ocs::comm::CloseRequest ccm_message;
               return_value = ccm_message.parse(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                message->payload.size());
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_WORK) {
                     /* we have to notice this CCM ... */
                     DPRINTF_LAYER(COMMD_LAYER, "client wants to disconnect ...");
                     connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                  } else if (connection->connection_sub_state == CL_COM_SENDING_CCM) {
                     /* We already started to send a CCM ... */
                     if (connection->was_accepted) {
                        DPRINTF_LAYER(COMMD_LAYER, "ignoring CCM from client, already sending a CCM to the client");
                     } else {
                        DPRINTF_LAYER(COMMD_LAYER,
                                      "already sending a CCM to client, setting sub state to CL_COM_RECEIVED_CCM, "
                                      "client wants also to disconnect ...");
                        connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                     }
                  } else if (connection->connection_sub_state == CL_COM_WAIT_FOR_CCRM) {
                     /* We already SENT a CCM ... */
                     if (connection->was_accepted) {
                        DPRINTF_LAYER(COMMD_LAYER, "ignoring CCM from client, already sent a CCM to the client");
                     } else {
                        DPRINTF_LAYER(COMMD_LAYER,
                                      "already sent a CCM to client, resetting sub state to CL_COM_RECEIVED_CCM, "
                                      "client wants also to disconnect ...");
                        connection->connection_sub_state = CL_COM_RECEIVED_CCM;
                     }
                  } else {
                     DPRINTF_LAYER(COMMD_LAYER,
                                   "Protocol Error: Received connection close message (CCM), but connection is not in "
                                   "expected sub state: %s", connection->sub_state_name());
                  }
               } else {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "Protocol Error: Received connection close message (CCM), but connection is not in "
                                "expected state: %s", connection->state_name());
               }
               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            case CL_MIH_DF_CCRM: {
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               received_list_lock.unlock();
               if (has_handler) {
                  received_queue_lock.unlock();
                  messages_ready_lock.unlock();
               }

               if (return_value != CL_RETVAL_OK) {
                  return return_value;
               }
               connection->add_debug_message(nullptr, message);

               // the CCRM carries nothing but its version, it is parsed to check its form
               ocs::comm::CloseResponse ccrm_message;
               return_value = ccrm_message.parse(reinterpret_cast<unsigned char *>(message->payload.data()),
                                                 message->payload.size());
               if (return_value != CL_RETVAL_OK) {
                  cl_com_free_message(&message);
                  return return_value;
               }
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_WAIT_FOR_CCRM) {
                     connection->connection_sub_state = CL_COM_DONE;  /* CLOSE message */
                     connection->data_write_flag = CL_COM_DATA_NOT_READY;
                  } else {
                     DPRINTF_LAYER(COMMD_LAYER,
                                   "Protocol Error: Received unexpected connection close response message (CCRM). "
                                   "Connection sub state: %s", connection->sub_state_name());
                  }
               } else {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "Protocol Error: Received unexpected connection close response message (CCRM) in "
                                "connection state: %s", connection->state_name());
               }

               cl_com_free_message(&message);
               return CL_RETVAL_OK;
            }
            default: {
               DPRINTF_LAYER(COMMD_LAYER, "received unsupported protocol message");
               return_value = cl_message_list_remove_receive(connection, received_list_lock, message);
               if (return_value == CL_RETVAL_OK) {
                  cl_com_free_message(&message);
               }
               connection->add_debug_message(nullptr, message);

               break;
            }
         }
      }

      if (new_message_for_queue) {
         if (connection->handler != nullptr) {
            /* increase counter for ready messages */
            connection->handler->received_message_queue->push(received_queue_lock, connection);
            connection->handler->messages_ready_for_read = connection->handler->messages_ready_for_read + 1;

            if (connection->handler->app_condition != nullptr) {
               connection->handler->app_condition->trigger(true);
            }
         }
      }

      received_list_lock.unlock();

      if (has_handler) {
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
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a connection
 */
static int cl_commlib_handle_connection_ack_timeouts(ocs::comm::Connection *connection) {
   cl_com_message_t *message = nullptr;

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
            connection->send_sim_message(&(connection->check_endpoint_mid));
            DPRINTF_LAYER(COMMD_LAYER, "check connection availability by sending sim to connection: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
         }
      }

#ifdef CL_DO_COMMLIB_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "checking timeouts for ack messages");
#endif
      /* lock received messages list */
      ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();

      /* get current timeout time */
      gettimeofday(&now, nullptr);
      ignore_timeouts = cl_com_get_ignore_timeouts_flag();

      const ocs::comm::MessageList::Messages &sent = connection->send_message_list->messages(send_list_lock);
      // the iterator moves on before its message is removed; removing a message leaves the others in place
      for (auto it = sent.begin(); it != sent.end();) {
         message = *it;
         ++it;
         if (message->message_state == CL_MS_PROTOCOL) {

            /*
             * Check out for SIRM's sent to connections when check_endpoint_flag was TRUE
             * This is Part 2/2 for connection alive tests.
             */
            if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
               if (message->message_sirm != nullptr) {
                  DPRINTF_LAYER(COMMD_LAYER, "got sirm from checked connection");
                  cl_message_list_remove_send(connection, send_list_lock, message);
                  DPRINTF_LAYER(COMMD_LAYER, "endpoint runtime: %d", (int) message->message_sirm->runtime);
                  if (message->message_sirm->info) {
                     DPRINTF_LAYER(COMMD_LAYER, "endpoint info: %s", message->message_sirm->info->c_str());
                  }
                  cl_com_free_message(&message);
                  connection->check_endpoint_mid = 0;
                  connection->check_endpoint_flag = false; /* now the next check can be done */
                  continue;
               }
            }
            timeout_time = (message->message_send_time).tv_sec + connection->handler->acknowledge_timeout;
            if (timeout_time <= now.tv_sec) {
               DPRINTF_LAYER(COMMD_LAYER, "ack timeout for message %d", (int) message->message_id);
               if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
                  connection->check_endpoint_mid = 0;
                  connection->check_endpoint_flag = false; /* now the next check can be done */
               }
               cl_message_list_remove_send(connection, send_list_lock, message);
               cl_com_free_message(&message);
            } else if (ignore_timeouts) {
               if (connection->connection_state == CL_CONNECTED &&
                   connection->connection_sub_state == CL_COM_WORK) {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "ignore ack timeout flag is set, but this connection is connected and waiting for ack "
                                "- continue waiting");
               } else {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "ignore ack timeout flag is set and connection is not connected - ignore timeout");
                  if (message->message_id == connection->check_endpoint_mid && connection->check_endpoint_mid != 0) {
                     connection->check_endpoint_mid = 0;
                     connection->check_endpoint_flag = false; /* now the next check can be done */
                  }
                  cl_message_list_remove_send(connection, send_list_lock, message);
                  cl_com_free_message(&message);
               }
            }
         }
      }
      /* unlock send messages list */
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
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a handle
 */
static int cl_commlib_check_connection_count(cl_com_handle_t *handle) {
   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* check max open connections */
   if (handle->max_con_close_mode != CL_ON_MAX_COUNT_OFF) {

      /* first lock the connection list */
      ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

      /* check if we exceed the max. connection count */
      if (handle->connection_list->size(connection_list_lock) >= handle->max_open_connections) {

         /* we have reached max connection count, set flag */
         if (!handle->max_connection_count_reached) {
            handle->max_connection_count_reached = true;
            DPRINTF_LAYER(COMMD_LAYER, "max open connection count reached");
         }

         /* still haven't found a connection to close */
         if (!handle->max_connection_count_found_connection_to_close) {
            ocs::comm::Connection *oldest_connection = nullptr;

            if (handle->max_con_close_mode == CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS) {
               /* try to find the oldest connected connection of type CL_CM_CT_MESSAGE */
               for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
                  if (connection->data_flow_type == CL_CM_CT_MESSAGE &&
                      connection->connection_state == CL_CONNECTED &&
                      connection->connection_sub_state == CL_COM_WORK &&
                      connection->auto_close_type == CL_CM_AC_ENABLED &&
                      connection != handle->last_receive_message_connection) {

                     /* we haven't selected an elem till now, take the first one */
                     if (oldest_connection == nullptr) {
                        oldest_connection = connection;
                     } else {
                        /* check if the actual elem is older than oldest_connection */
                        if (connection->last_transfer_time.tv_sec <
                            oldest_connection->last_transfer_time.tv_sec) {
                           oldest_connection = connection;
                        } else {
                           if (connection->last_transfer_time.tv_sec ==
                               oldest_connection->last_transfer_time.tv_sec) {
                              if (connection->last_transfer_time.tv_usec <
                                  oldest_connection->last_transfer_time.tv_usec) {
                                 oldest_connection = connection;
                              }
                           }
                        }
                     }
                  }
               }
            }

            /* close connection ( if found ) */
            if (oldest_connection != nullptr) {
               oldest_connection->send_ccm_message();
               oldest_connection->connection_sub_state = CL_COM_SENDING_CCM;
               handle->max_connection_count_found_connection_to_close = true;
               DPRINTF_LAYER(COMMD_LAYER, "closing connection to host: %s",
                             oldest_connection->remote->comp_host.c_str());
               DPRINTF_LAYER(COMMD_LAYER, "component name: %s", oldest_connection->remote->comp_name.c_str());
               DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) oldest_connection->remote->comp_id);
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "can't close any connection");
               handle->max_connection_count_found_connection_to_close = false;
            }
         }

         /* we have found a connection to close, check if closing is still in progress */
         if (handle->max_connection_count_found_connection_to_close) {
            int is_still_in_list = 0;
            for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
               if (connection->data_flow_type == CL_CM_CT_MESSAGE &&
                   connection->connection_state == CL_CONNECTED &&
                   connection->connection_sub_state != CL_COM_WORK) {
                  DPRINTF_LAYER(COMMD_LAYER, "processing close of connection to host: %s",
                                connection->remote->comp_host.c_str());
                  DPRINTF_LAYER(COMMD_LAYER, "component name: %s", connection->remote->comp_name.c_str());
                  DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) connection->remote->comp_id);
                  is_still_in_list = 1;
                  break;
               }
            }
            if (is_still_in_list == 0) {
               handle->max_connection_count_found_connection_to_close = false;
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "still waiting for closing of connection");
            }
         }
      } else {
         /* we have enough free connections, check if connection count reached flag is set */
         if (handle->max_connection_count_reached) {
            handle->max_connection_count_reached = false;
            handle->max_connection_count_found_connection_to_close = false;
            DPRINTF_LAYER(COMMD_LAYER, "new connections enabled again");
         }
      }
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Send the queued debug messages to the connected debug clients (`qping -dump`)
 *
 * The connection list is locked by a scoped guard; the send message lists are held by
 * guards only around the regions that use them. The queued lines are taken out of the debug message list in
 * batches, until it stays empty, so that lines appended meanwhile go out in the same call. Without a connected
 * debug client the debug message creation is turned off.
 *
 * @param handle the handle
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS or CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED
 */
static int cl_commlib_handle_debug_clients(cl_com_handle_t *handle) {
   bool flushed_client = false;
   bool had_data_to_flush = false;


   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no handle specified");
      return CL_RETVAL_PARAMS;
   }

   if (handle->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_OFF) {
      DPRINTF_LAYER(COMMD_LAYER, "debug clients not enabled");
      return CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED;
   }

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

   ocs::comm::StringList *debug_list = &handle->debug_client_setup->dc_debug_list;
   DPRINTF_LAYER(COMMD_LAYER, "elements to flush: %d", static_cast<int>(debug_list->size()));

   for (std::vector<std::string> batch = debug_list->take_all(); !batch.empty(); batch = debug_list->take_all()) {
      had_data_to_flush = true;
      for (const std::string &line : batch) {
         for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
            if (connection->data_flow_type == CL_CM_CT_STREAM && connection->connection_state == CL_CONNECTED) {
               if (connection->remote->comp_name == CL_COM_DEBUG_CLIENT_NAME) {
                  cl_com_message_t *message = nullptr;

                  /* flush debug client */
                  DPRINTF_LAYER(COMMD_LAYER, "flushing debug client: \"%s/%s/%d\"",
                                connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                                (int) connection->remote->comp_id);

                  if (cl_com_setup_message(&message, connection,
                                           ocs::ByteBuffer::copy_of(line.data(), line.size()),
                                           CL_MIH_MAT_NAK, 0, 0) == CL_RETVAL_OK) {
                     cl_message_list_append_send_locking(connection, message);
                  }
                  flushed_client = true;
               }
            }
         }
      }
   }

   if (had_data_to_flush && !flushed_client) {
      /* no connected debug clients, turn off debug message flushing */
      DPRINTF_LAYER(COMMD_LAYER, "disable debug client message creation");
      handle->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_OFF;
      cl_com_default_application_debug_client_callback(0, handle->debug_client_setup->dc_app_log_level);
   }

   connection_list_lock.unlock();

   if (flushed_client) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            /* we just want to trigger write , no wait for read*/
            DPRINTF_LAYER(COMMD_LAYER, "trigger write thread");
            cl_commlib_trigger_thread_event(handle->write_thread);
            break;
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Release a statistics block
 * @param statistic the block, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_handle_statistic(cl_com_handle_statistic_t **statistic) {

   if (statistic == nullptr || *statistic == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::uti::destroy(*statistic);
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

   // terminates on out of memory (CS-3105)
   *statistics = ocs::uti::create<cl_com_handle_statistic_t>();

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   if ((ret_val = cl_commlib_calculate_statistic(handle, true, &connection_list_lock)) == CL_RETVAL_OK) {
      **statistics = *handle->statistic;
      if ((*statistics)->application_info.empty()) {
         (*statistics)->application_info = "not available";
      }
   }
   connection_list_lock.unlock();

   if (ret_val != CL_RETVAL_OK) {
      cl_com_free_handle_statistic(statistics);
   }
   return ret_val;
}

/** @brief Put an application descriptor into the commlib's `poll()`
 *
 * Saves the application from running a second event loop beside the
 * commlib's.
 *
 * The connection list is held by a scoped guard while it is searched; the file descriptor list, created with the
 * handle, replaces an entry for the same descriptor under its own mutex.
 *
 * @warning The callback runs while the file descriptor list of the handle is locked. It must not register or
 * unregister descriptors or set a write wish (cl_com_external_fd_register(), cl_com_external_fd_unregister(),
 * cl_com_external_fd_set_write_ready()): the lock is not recursive, the call deadlocks (undefined behaviour of
 * std::mutex). To drop its own descriptor, a callback returns a value other than #CL_RETVAL_OK; a broken
 * descriptor is dropped whatever its callback returns.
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
   DENTER(COMMD_LAYER);
   int con_fd = -1;

   if (handle == nullptr || !cl_com_is_valid_fd(fd) || callback == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* check if the fd is already registered in the connection list */

   // a client handle has no service connection
   if (handle->service_handler != nullptr) {
      handle->service_handler->get_fd(&con_fd);
   }
   if (fd == con_fd) {
      DRETURN(CL_RETVAL_DUP_SOCKET_FD_ERROR);
   }

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
      connection->get_fd(&con_fd);
      if (fd == con_fd) {
         DRETURN(CL_RETVAL_DUP_SOCKET_FD_ERROR);
      }
   }
   connection_list_lock.unlock();

   cl_com_fd_data_t new_fd{};
   new_fd.fd = fd;
   new_fd.callback = callback;
   new_fd.select_mode = mode;
   new_fd.user_data = user_data;

   /* if the fd already extists, it is replaced */
   if (handle->file_descriptor_list->register_fd(new_fd)) {
      DPRINTF_LAYER(COMMD_LAYER, "fd was already registered, will be overwritten with the new one");
   }
   DRETURN(CL_RETVAL_OK);
}

/** @brief Take an application descriptor back out
 * @param handle the handle
 * @param fd the descriptor
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if the descriptor is not registered or an argument is invalid
 */
int cl_com_external_fd_unregister(cl_com_handle_t *handle, int fd) {
   if (handle == nullptr || !cl_com_is_valid_fd(fd) || handle->file_descriptor_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return handle->file_descriptor_list->unregister_fd(fd) ? CL_RETVAL_OK : CL_RETVAL_PARAMS;
}

/** @brief Tell the commlib the application has something to write on a descriptor
 * @param handle the handle
 * @param fd the descriptor
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if the descriptor is not registered or an argument is invalid
 */
int cl_com_external_fd_set_write_ready(cl_com_handle_t *handle, int fd) {
   if (handle == nullptr || !cl_com_is_valid_fd(fd) || handle->file_descriptor_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (!handle->file_descriptor_list->set_write_ready(fd)) {
      return CL_RETVAL_PARAMS;
   }
   cl_commlib_trigger_thread_event(handle->write_thread);
   return CL_RETVAL_OK;
}

/** @brief Default callback for an application debug client: writes its state as debug messages
 *
 * @param dc_connected 1 if an application debug client is connected, else 0
 * @param debug_level the debug level the client asked for
 */
static void cl_com_default_application_debug_client_callback(int dc_connected, int debug_level) {
   if (dc_connected == 1) {
      DPRINTF_LAYER(COMMD_LAYER, "a application debug client is connected");
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no application debug client connected");
   }

   DPRINTF_LAYER(COMMD_LAYER, "debug level is: %d", debug_level);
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

   // measured without a buffer: snprintf() returns the length of the text it would print
   const int text_len = snprintf(nullptr, 0, CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING,
                                 (unsigned long) debug_message_tag,
                                 time_now,
                                 message);
   dm_buffer_len = (text_len > 0 ? static_cast<unsigned long>(text_len) : 0) + 1;

   // zero filled, so the scan below finds no newline behind the terminating NUL
   std::vector<char> dm_buffer(dm_buffer_len);
   unsigned long i;
   int found_last = 0;
   snprintf(dm_buffer.data(), dm_buffer_len, CL_DEBUG_DMT_APP_MESSAGE_FORMAT_STRING,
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
   handle->debug_client_setup->dc_debug_list.append(dm_buffer.data());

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
 * @param error receives the reason when it could not be; may also hold a diagnostic on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_check_refresh_server_context(cl_com_handle_t *handle, bool &was_renewed, std::string &error) {
   DENTER(COMMD_LAYER);
   int ret_val = CL_RETVAL_OK;
   was_renewed = false;

   // We lock the connection list.
   // This should ensure that the openssl context will not be accessed (when creating new connections).
   std::optional<ocs::comm::ConnectionList::Lock> connection_list_lock;
   if (handle != nullptr) {
      connection_list_lock.emplace(handle->connection_list->lock());
   }

   if (handle != nullptr && handle->ssl_server_context != nullptr) {
      if (handle->ssl_server_context->certificate_recreate_required()) {
         DPRINTF("===> context needs to be recreated\n");
         // Create a copy of the context with a new certificate
         ocs::uti::OpenSSL::OpenSSLContext *new_ssl_server_context =
                 ocs::uti::OpenSSL::OpenSSLContext::create(handle->ssl_server_context.get(), error, true);
         if (new_ssl_server_context != nullptr) {
            // Make sure that the context will be deleted once the last connection using it has been closed:
            // replacing it hands the old one to OpenSSLContext::mark_context_for_deletion()
            DPRINTF("  -> got a new context, marking old one for deletion - it will still be used by open connections\n");
            DPRINTF("  -> using new context in handle\n");
            handle->ssl_server_context.reset(new_ssl_server_context);
            was_renewed = true;
         } else {
            ret_val = CL_RETVAL_SSL_CERTIFICATE_ERROR;
            DPRINTF_LAYER(COMMD_LAYER, "failed to create new OpenSSLContext for certificate refresh %s", error.c_str());
            // we keep the old context with a certificate which will probably expire soon - try again later
         }
      }
   } else {
      if (handle == nullptr) {
         error = "cl_commlib_check_refresh_server_context: nullptr passed as commlib handle";
      } else {
         error = "cl_commlib_check_refresh_server_context: ssl_server_context is nullptr";
      }
      ret_val = CL_RETVAL_PARAMS;
   }

   // Now the handle can be used again to work on connections.
   connection_list_lock.reset();

   DRETURN(ret_val);
}
#endif

/**
 * @brief Update the statistics of a handle, at most once a second unless forced
 *
 * The connection list is locked by a scoped guard unless the caller holds it, cl_com_application_mutex while the
 * status function of the application is called.
 *
 * @param handle the handle
 * @param force_update update even if the last update is less than a second ago
 * @param held_lock the caller's guard of the connection list if it holds the list, else nullptr
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS without a handle
 */
static int cl_commlib_calculate_statistic(cl_com_handle_t *handle, const bool force_update,
                                          const ocs::comm::ConnectionList::Lock *held_lock) {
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

   cl_com_con_statistic_t *con_stat = nullptr;
   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no handle specified");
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
         DPRINTF_LAYER(COMMD_LAYER, "skipping statistic update - update time not reached");
         return CL_RETVAL_OK;
      }
   }

   auto own_lock = handle->connection_list->lock(std::defer_lock);
   if (held_lock == nullptr) {
      own_lock.lock();
   }
   const ocs::comm::ConnectionList::Lock &connection_list_lock = held_lock != nullptr ? *held_lock : own_lock;
   gettimeofday(&now, nullptr);  /* right after getting the lock */

   handle->last_statistic_update_time.tv_sec = now.tv_sec;
   handle->last_statistic_update_time.tv_usec = now.tv_usec;

   handle_time_now = now.tv_sec + (now.tv_usec / 1000000.0);
   handle_time_last = handle->statistic->last_update.tv_sec + (handle->statistic->last_update.tv_usec / 1000000.0);
   handle_time_range = handle_time_now - handle_time_last;

   DPRINTF_LAYER(COMMD_LAYER, "performing statistic update");
   handle->statistic->last_update.tv_sec = now.tv_sec;
   handle->statistic->last_update.tv_usec = now.tv_usec;

   /* get application status */
   ocs::uti::ScopedMutex application_mutex_lock("cl_com_application_mutex", &cl_com_application_mutex);
   handle->statistic->application_status = 99999;
   if (cl_com_application_status_func != nullptr) {
      std::string info;
      handle->statistic->application_status = cl_com_application_status_func(&info);
      handle->statistic->application_info = std::move(info);
   }
   application_mutex_lock.unlock();

   con_per_second = handle->statistic->new_connections / handle_time_range;

   handle->statistic->new_connections = 0;
   handle->statistic->unsend_message_count = 0;
   handle->statistic->unread_message_count = 0;
   handle->statistic->nr_of_connections = handle->connection_list->size(connection_list_lock);
   for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
      con_stat = connection->statistic.get();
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
                                                   connection->send_message_list->size();
         handle->statistic->unread_message_count = handle->statistic->unread_message_count +
                                                   connection->received_message_list->size();
      }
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


   DPRINTF_LAYER(COMMD_LAYER, "time_range:            %.3f", handle_time_range);

   DPRINTF_LAYER(COMMD_LAYER, "new connections/sec:   %.3f", con_per_second);

   DPRINTF_LAYER(COMMD_LAYER, "sent ratio:            %.3f", send_pay_load);
   DPRINTF_LAYER(COMMD_LAYER, "sent kbit/s:           %.3f", kbits_sent);
   DPRINTF_LAYER(COMMD_LAYER, "real sent kbit/s:      %.3f", real_kbits_sent);


   DPRINTF_LAYER(COMMD_LAYER, "receive ratio:         %.3f", receive_pay_load);
   DPRINTF_LAYER(COMMD_LAYER, "received kbit/s:       %.3f", kbits_received);
   DPRINTF_LAYER(COMMD_LAYER, "real received kbit/s:  %.3f", real_kbits_received);


   DPRINTF_LAYER(COMMD_LAYER, "sent kbyte:            %.3f", (double) handle->statistic->bytes_sent / 1024.0);
   DPRINTF_LAYER(COMMD_LAYER, "real sent kbyte:       %.3f", (double) handle->statistic->real_bytes_sent / 1024.0);


   DPRINTF_LAYER(COMMD_LAYER, "received kbyte:        %.3f", (double) handle->statistic->bytes_received / 1024.0);
   DPRINTF_LAYER(COMMD_LAYER, "real received kbyte:   %.3f", (double) handle->statistic->real_bytes_received / 1024.0);


   DPRINTF_LAYER(COMMD_LAYER, "unsend_message_count:  %ld", handle->statistic->unsend_message_count);

   DPRINTF_LAYER(COMMD_LAYER, "unread_message_count:  %ld", handle->statistic->unread_message_count);

   DPRINTF_LAYER(COMMD_LAYER, "open connections:      %ld", handle->statistic->nr_of_connections);

   DPRINTF_LAYER(COMMD_LAYER, "application state:     %ld", handle->statistic->application_status);

   if (!handle->statistic->application_info.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "application state:     %s", handle->statistic->application_info.c_str());
   }

   handle->statistic->bytes_sent = 0;
   handle->statistic->bytes_received = 0;
   handle->statistic->real_bytes_sent = 0;
   handle->statistic->real_bytes_received = 0;

   return CL_RETVAL_OK;
}

/** @brief Finish the setup of a connection that has just completed its connect handshake
 *
 * Resets the stream buffer positions, and for an accepted connection whose client announced a service port
 * appends the client as a known endpoint.
 *
 * @param connection the connection
 * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for a nullptr connection
 */
static int cl_commlib_finish_request_completeness(ocs::comm::Connection *connection) {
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
      if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
         if (connect_port > 0) {
            DPRINTF_LAYER(COMMD_LAYER, "comp_host : %s", connection->remote->comp_host.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "comp_name : %s", connection->remote->comp_name.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "comp_id   : %d", (int) connection->remote->comp_id);
            DPRINTF_LAYER(COMMD_LAYER, "new connected client can be reached at port %d", (int) connect_port);
            if (connection->auto_close_type == CL_CM_AC_ENABLED) {
               DPRINTF_LAYER(COMMD_LAYER, "new connected client supports auto close");
            }
            cl_com_append_known_endpoint(connection->remote.get(), connect_port, connection->auto_close_type, false);

         } else {
            DPRINTF_LAYER(COMMD_LAYER, "client does not provide service port");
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
 * @return CL_RETVAL_OK, CL_RETVAL_SEND_ERROR if the message could not be sent completely, else the error of the
 *         write or another `CL_RETVAL_*` code
 */
static int cl_commlib_handle_connection_write(ocs::comm::Connection *connection) {
   cl_com_message_t *message = nullptr;
   int return_value = CL_RETVAL_OK;
   struct timeval now;
   int connect_port = 0;

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (connection->data_flow_type == CL_CM_CT_STREAM) {

      ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
      const ocs::comm::MessageList::Messages &queued = connection->send_message_list->messages(send_list_lock);

      if (!queued.empty()) {
         message = queued.front();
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
         return_value = connection->write(reinterpret_cast<cl_byte_t *>(message->payload.data()) +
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
         if (cl_message_list_remove_send(connection, send_list_lock, message) == CL_RETVAL_OK) {
            cl_com_free_message(&message);
         }

         if (queued.empty()) {
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         } else {
            connection->data_write_flag = CL_COM_DATA_READY;
         }

         send_list_lock.unlock();

         /* set last transfer time of connection */
         gettimeofday(&connection->last_transfer_time, nullptr);

         /* Touch endpoint, he is still active */
         if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
            cl_com_append_known_endpoint(connection->remote.get(), connect_port, connection->auto_close_type, false);
         }
      }
   } else if (connection->data_flow_type == CL_CM_CT_MESSAGE) {

      ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
      const ocs::comm::MessageList::Messages &queued = connection->send_message_list->messages(send_list_lock);
#ifdef CL_DO_COMMLIB_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "number of messages in send list: %d", (int)queued.size());
#endif

      const auto to_send = ocs_commlib_find_unsent(queued, queued.begin());
      if (to_send == queued.end()) {
         connection->data_write_flag = CL_COM_DATA_NOT_READY;
         return CL_RETVAL_OK;
      }
      message = *to_send;
      // stays valid when the message is removed below; the list is not unlocked before it is used
      const auto after_to_send = std::next(to_send);

      if (message->message_state == CL_MS_INIT_SND) {
         // the GMSH announcing the MIH, written by the same code the wire format tests call (CS-3741)
         ocs::comm::FormatResult mih_sizes;
         const int format_retval = ocs_commlib_mih_of(message).format_with_gmsh(connection->data_write_buffer.get(),
                                                                                connection->data_buffer_size,
                                                                                mih_sizes);
         if (format_retval != CL_RETVAL_OK) {
            return format_retval;
         }

         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + connection->handler->write_timeout;
         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = mih_sizes.gmsh_size;
         message->message_snd_pointer = 0;
         message->message_state = CL_MS_SND_GMSH;
      }

      if (message->message_state == CL_MS_SND_GMSH) {
         unsigned long written = 0;
         return_value = connection->write(&(connection->data_write_buffer[connection->data_write_buffer_pos]),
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
               DPRINTF_LAYER(COMMD_LAYER, "recalculate write buffer timeout time (CL_MS_SND_GMSH)");
            }
            return return_value;
         }
         if (connection->data_write_buffer_to_send > 0) {
            return CL_RETVAL_SEND_ERROR;
         }
         connection->statistic->real_bytes_sent =
                 connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;

         // the MIH the GMSH announced: format_with_gmsh() took its dl from the same formatting of the same header
         const int mih_written =
            ocs_commlib_mih_of(message).format(connection->data_write_buffer.get(), connection->data_buffer_size);
         if (mih_written <= 0) {
            // format() wrote nothing; the GMSH bytes still in the buffer must not go out as the MIH
            return CL_RETVAL_UNKNOWN;
         }

#ifdef CL_DO_COMMLIB_DEBUG
          DPRINTF_LAYER(COMMD_LAYER, "write buffer: %s", ocs::uti::or_null((char*)connection->data_write_buffer.get()));
          DPRINTF_LAYER(COMMD_LAYER, "CL_MS_SND_GMSH, MIH: %s",
                        ocs::uti::or_null((char*)connection->data_write_buffer.get()));
#endif

         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = static_cast<unsigned long>(mih_written);

         message->message_snd_pointer = 0;
         message->message_state = CL_MS_SND_MIH;
      }

      if (message->message_state == CL_MS_SND_MIH) {
         unsigned long written = 0;
         return_value = connection->write(&(connection->data_write_buffer[connection->data_write_buffer_pos]),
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
               DPRINTF_LAYER(COMMD_LAYER, "recalculate write buffer timeout time (CL_MS_SND_MIH)");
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
         return_value = connection->write(reinterpret_cast<cl_byte_t *>(message->payload.data()) +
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
               DPRINTF_LAYER(COMMD_LAYER, "recalculate write buffer timeout time (CL_MS_SND)");
            }
            return return_value;
         }
         if (message->message_snd_pointer == message->message_length) {
            if (connection->handler->app_condition != nullptr) {
               connection->handler->app_condition->trigger(true);
            }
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
            if (connection->get_connect_port(&connect_port) == CL_RETVAL_OK) {
               cl_com_append_known_endpoint(connection->remote.get(), connect_port, connection->auto_close_type, false);
            }
         }

         switch (message->message_df) {
            case CL_MIH_DF_CCM:
               DPRINTF_LAYER(COMMD_LAYER, "sent connection close message (CCM) to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               if (connection->connection_state == CL_CONNECTED) {
                  if (connection->connection_sub_state == CL_COM_SENDING_CCM) {
                     connection->connection_sub_state = CL_COM_WAIT_FOR_CCRM;
                  } else if (connection->connection_sub_state == CL_COM_RECEIVED_CCM) {
                     DPRINTF_LAYER(COMMD_LAYER,
                                   "now sent a CCM to client, but substate is CL_COM_RECEIVED_CCM, client wants also "
                                   "to disconnect ...");
                  } else {
                     DPRINTF_LAYER(COMMD_LAYER, "Protocol Error: Unexpected substate for CL_CONNECTED connection: %s",
                                   connection->sub_state_name());
                  }
               } else {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "Protocol Error: Sent CCM message not in CL_CONNECTED state. Connection state is: %s",
                                connection->state_name());
               }
               break;

            case CL_MIH_DF_CCRM:
               DPRINTF_LAYER(COMMD_LAYER, "sent connection close response message (CCRM) to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               if (connection->connection_sub_state == CL_COM_SENDING_CCRM) {
                  connection->connection_sub_state = CL_COM_DONE;   /* CLOSE message */
                  connection->data_write_flag = CL_COM_DATA_NOT_READY;
                  /* This client has been gone forever, remove his port from endpoint list */
                  cl_com_remove_known_endpoint(connection->remote.get());
               } else {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "Protocol Error: Sent connection close response message (CCRM) with connection sub "
                                "state: %s", connection->sub_state_name());
               }
               if (connection->connection_state != CL_CONNECTED) {
                  DPRINTF_LAYER(COMMD_LAYER,
                                "Protocol Error: Sent CCRM message not in CL_CONNECTED state. Connection state is: %s",
                                connection->state_name());
               }
               break;

            case CL_MIH_DF_BIN:
               DPRINTF_LAYER(COMMD_LAYER, "sent binary message to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_XML:
               DPRINTF_LAYER(COMMD_LAYER, "sent XML message to: \"%s/%s/%d\"", connection->remote->comp_host.c_str(),
                             connection->remote->comp_name.c_str(), (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_AM:
               DPRINTF_LAYER(COMMD_LAYER, "sent acknowledge message (AM) to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_SIM:
               DPRINTF_LAYER(COMMD_LAYER, "sent status information message (SIM) to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               break;
            case CL_MIH_DF_SIRM:
               DPRINTF_LAYER(COMMD_LAYER, "sent status information response message (SIRM) to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
               break;

            default:
               DPRINTF_LAYER(COMMD_LAYER, "unexpected data format sent to: \"%s/%s/%d\"",
                             connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             (int) connection->remote->comp_id);
         }
         connection->write_buffer_timeout_time = 0;
         gettimeofday(&message->message_send_time, nullptr);
         connection->add_debug_message(nullptr, message);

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
                  if (cl_message_list_remove_send(connection, send_list_lock, message) == CL_RETVAL_OK) {
                     cl_com_free_message(&message);
#ifdef CL_DO_COMMLIB_DEBUG
                     DPRINTF_LAYER(COMMD_LAYER, "last sent message removed from send_message_list");
#endif
                  }
               } else {
                  message->message_state = CL_MS_PROTOCOL;  /* wait for ACK, do not delete message */
               }
         } /* switch */

         /* try to find out if there are more messages to send */
         if (ocs_commlib_find_unsent(queued, after_to_send) == queued.end()) {
            /* no messages to send, data is not ready */
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         }
      }
      send_list_lock.unlock();
   }
   return return_value;
}

/**
 * @brief tell whether the peer of the connection to an endpoint sends no more messages
 *
 * A peer sends no message after its connection close message (CCM). Once the CCM is received,
 * a response the application still waits for can no longer arrive. The peer itself waits for the
 * connection close response (CCRM), which is only sent when the application has fetched all
 * received messages - an application blocked in waiting for the response would keep both sides
 * waiting until a timeout, e.g. sge_execd in a GDI request and a shutting down sge_qmaster.
 *
 * @param handle               the commlib handle
 * @param un_resolved_hostname host name of the endpoint
 * @param component_name       component name of the endpoint
 * @param component_id         component id of the endpoint
 * @return true if a connection to the endpoint exists and its peer sends no more messages
 */
static bool cl_commlib_peer_sends_no_more_messages(cl_com_handle_t *handle,
                                                   const char *un_resolved_hostname,
                                                   char *component_name,
                                                   unsigned long component_id) {
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      return false;
   }

   std::string unique_hostname;
   struct in_addr in_addr;
   if (ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr) !=
       CL_RETVAL_OK) {
      return false;
   }

   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id,
                               in_addr);

   bool ret = false;
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   const ocs::comm::Connection *connection =
      handle->connection_list->find(connection_list_lock, receiver);
   if (connection != nullptr) {
      if (connection->connection_state == CL_CLOSING) {
         ret = true;
      } else if (connection->connection_state == CL_CONNECTED) {
         ret = connection->connection_sub_state == CL_COM_RECEIVED_CCM ||
               connection->connection_sub_state == CL_COM_SENDING_CCRM ||
               connection->connection_sub_state == CL_COM_DONE;
      }
   }
   return ret;
}

#if defined(ENABLE_DEBUG_CHECKS)
namespace {
   std::atomic<ocs_commlib_receive_hook_t> receive_hook{nullptr};   ///< see ocs_commlib_set_receive_hook()
}

/** @brief Install the test hook of cl_commlib_receive_message() (debug builds only, CS-3439)
 * @param hook the hook, nullptr removes it
 */
void
ocs_commlib_set_receive_hook(const ocs_commlib_receive_hook_t hook) {
   receive_hook.store(hook, std::memory_order_release);
}

/** @brief Call the test hook of cl_commlib_receive_message(), if one is installed
 * @param point where the hook is called
 * @param connection the connection the message came in on; the hook only compares it
 * @param valid the result of the validity check, false at `released`
 */
static void
ocs_commlib_call_receive_hook(const ocs_commlib_receive_hook_point point, const ocs::comm::Connection *connection,
                              const bool valid) {
   if (const ocs_commlib_receive_hook_t hook = receive_hook.load(std::memory_order_acquire); hook != nullptr) {
      hook(point, connection, valid);
   }
}
#endif

/** @brief Acknowledge a message the application took and run the close processing of its connection (CS-3439)
 *
 * Called by cl_commlib_receive_message() after it released the messages ready mutex and the received message
 * queue, so the connection list (entry 4 of @ref commlib_lock_order) may be taken. From the release on, the
 * connection may have been closed and freed, and a new connection may even have been appended at the same
 * address. The connection list therefore checks with `contains(lock, connection, mark)` that the connection is still
 * in the list and was appended no later than @p mark was read, see ocs::comm::ConnectionList. Only then the
 * acknowledge is queued (the send message list, entry 8, is taken under the connection list), the connection close
 * processing runs and the connection is remembered as #cl_com_handle_t::last_receive_message_connection, all under
 * the connection list lock the other threads change the connection state under. A connection that is gone gets
 * neither: its peer sees the connection close instead of the acknowledge.
 *
 * @param handle the handle
 * @param connection the connection the message came in on; only compared until the check passed
 * @param mark the mark of the connection list, read while the messages ready mutex kept the connection alive
 * @param message the message the application took; still owned by the receiving call
 * @return true if a protocol message was queued, so the write side has to be triggered
 */
static bool
ocs_commlib_acknowledge_received(cl_com_handle_t *handle, ocs::comm::Connection *connection,
                                 const ocs::comm::ConnectionList::Mark mark,
                                 [[maybe_unused]] cl_com_message_t *message) {
#if defined(ENABLE_DEBUG_CHECKS)
   ocs_commlib_call_receive_hook(ocs_commlib_receive_hook_point::released, connection, false);
#endif
   bool message_sent = false;
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   const bool valid = handle->connection_list->contains(connection_list_lock, connection, mark);
   if (valid) {
#ifndef CL_DO_SEND_ACK_AT_COMMLIB_LAYER
      /* send acknowledge for CL_MIH_MAT_ACK type (application removed message from buffer) */
      if (message->message_mat == CL_MIH_MAT_ACK) {
         connection->send_ack_message(message);
         message_sent = true;
      }
#endif /* CL_DO_SEND_ACK_AT_COMMLIB_LAYER */
      if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
         message_sent = true;
      }
      handle->last_receive_message_connection = connection;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection of the received message is gone, no acknowledge and close processing");
   }
   connection_list_lock.unlock();
#if defined(ENABLE_DEBUG_CHECKS)
   ocs_commlib_call_receive_hook(ocs_commlib_receive_hook_point::checked, connection, valid);
#endif
   return message_sent;
}

/** @brief Take the next received message
 *
 * The messages ready mutex, the received message queue and the received message list of a connection are held by
 * scoped guards while a ready message is searched (lock order: mutex, queue, list); none of them is held while the
 * function waits for a message. The acknowledge and the close processing of the connection the message came in on
 * run after they are released, under the connection list and only if the connection is still the same one, see
 * ocs_commlib_acknowledge_received() (CS-3439).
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
 * @note The host and component parameters are ignored, filtering is not
 *       supported; a message from any peer is taken.
 * @note The caller must not hold the connection list lock or any lock that comes after it in
 *       @ref commlib_lock_order.
 */
int cl_commlib_receive_message(cl_com_handle_t *handle,
                               char *un_resolved_hostname,
                               char *component_name,
                               unsigned long component_id,
                               bool synchron,
                               unsigned long response_mid,
                               cl_com_message_t **message,
                               cl_com_endpoint_t **sender) {
   DENTER(COMMD_LAYER);
   ocs::comm::Connection *connection = nullptr;


   long my_timeout = 0;
   struct timeval now;
   int leave_reason = CL_RETVAL_OK;
   int message_match = 1;
   int return_value;

   cl_commlib_check_callback_functions();

   if (handle == nullptr || message == nullptr || *message != nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (synchron) {
      gettimeofday(&now, nullptr);
      my_timeout = now.tv_sec + handle->synchron_receive_timeout;
   }

   if (un_resolved_hostname != nullptr || component_name != nullptr || component_id != 0) {
      DPRINTF_LAYER(COMMD_LAYER, "message filtering not supported");
   }

   do {
      leave_reason = CL_RETVAL_OK;

      // When waiting for a response, check the connection before the received messages:
      // a response which was sent arrived before the peer's CCM and is found by the search below.
      const bool response_impossible =
         synchron && response_mid != 0 &&
         cl_commlib_peer_sends_no_more_messages(handle, un_resolved_hostname, component_name,
                                                component_id);

      /* return if there are no connections in list */

      /* If messages_ready_for_read is > 0 there are messages with state CL_MS_READY in receive
       * message lists for application
       */
      // lock order: messages ready mutex, received message queue, received message list (see @ref commlib_lock_order)
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
      if (handle->messages_ready_for_read != 0) {
         /* when accessing a connection from the received_message_queue it is
          * important to hold the messages_ready_mutex lock, because
          * cl_connection_list_destroy_connections_to_close() will also lock
          * the mutex to remove all queue entries referencing to a connection
          * which will be removed. So as long the messages_ready_mutex lock
          * is owned the connection is valid!
          */


         ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
         // the walk ends with the first removal of an entry (it returns), so the queue is not changed under it
         for (ocs::comm::Connection *queued : handle->received_message_queue->entries(received_queue_lock)) {
            connection = queued;

            // a carrier of a closed connection holds no responses, and its message ids are not those of the
            // connection the response is awaited on (CS-3627)
            if (response_mid != 0 && connection->is_carrier) {
               continue;
            }

            /* TODO: filter messages for endpoint, if specified and open connection if necessary  (use cl_commlib_open_connection()) */

            /* try to find complete received message in received message list of this connection */
            ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
            // the walk ends with the removal of a message (it returns), so the list is not changed under it
            for (cl_com_message_t *candidate : connection->received_message_list->messages(received_list_lock)) {
               if (candidate->message_state == CL_MS_READY) {
                  message_match = 1;  /* always match the message */

                  /* try to find response for mid */
                  /* TODO: Just return a matching response_mid !!!  0 = match all else match response_id */
                  if (response_mid != 0) {
                     if (candidate->message_response_id != response_mid) {
                        /* if the response_mid parameter is set we can't return this message because
                           the response id is not the same. -> We have to wait for the correct message */
                        if (response_mid > connection->last_send_message_id || connection->last_send_message_id == 0) {
                           DPRINTF_LAYER(COMMD_LAYER, "protocol error: can't wait for unsent message!!!");
                           DRETURN(CL_RETVAL_PROTOCOL_ERROR);
                        }

                        if (response_mid > candidate->message_response_id) {
                           DPRINTF_LAYER(COMMD_LAYER,
                                         "protocol error: There is still a lower message id than requested");
                        }

                        message_match = 0;
                     } else {
                        DPRINTF_LAYER(COMMD_LAYER, "received response for message id %d", (int) response_mid);
                     }
                  } else {
                     /* never return a message with response id  when response_mid is 0 */
                     if (candidate->message_response_id != 0) {
                        if (handle->do_shutdown.load(std::memory_order_acquire) != 2) {
                           DPRINTF_LAYER(COMMD_LAYER, "message response id is set for this message: %d",
                                         (int) candidate->message_response_id);
                           message_match = 0;
                        } else {
                           /* this is handle shutdown mode without returning any message to application */
                           /* cl_commlib_shutdown_handle() has to delete this message */
                           DPRINTF_LAYER(COMMD_LAYER, "returning response message without request: %d",
                                         (int) candidate->message_response_id);
                        }
                     }
                  }

                  if (message_match == 1) {
                     /* remove message from received message list*/
                     *message = candidate;
                     DPRINTF_LAYER(COMMD_LAYER, "fetched message from received message queue");
                     cl_message_list_remove_receive(connection, received_list_lock, *message);

                     /* release the message list */
                     received_list_lock.unlock();

                     if (sender != nullptr) {
                        *sender = cl_com_dup_endpoint(connection->remote.get());
                     }
                     // the id of a message of a closed connection must not be answered (CS-3627)
                     if (connection->is_carrier) {
                        (*message)->message_id = CL_DEFINE_PARKED_MESSAGE_ID;
                     }

                     // the connection is alive while the messages ready mutex is held, so the mark read here is
                     // not older than its serial (CS-3439, see ocs::comm::ConnectionList)
                     const ocs::comm::ConnectionList::Mark mark = handle->connection_list->mark();

                     /* decrease counter for ready messages */
                     handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                     handle->received_message_queue->remove_first(received_queue_lock, connection);
                     received_queue_lock.unlock();
                     messages_ready_lock.unlock();

                     // the connection list comes before the messages ready mutex in the lock order, so the
                     // acknowledge and the close processing run only now, after a validity check
                     if (ocs_commlib_acknowledge_received(handle, connection, mark, *message)) {
                        switch (cl_com_create_threads) {
                           case CL_NO_THREAD:
                              DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
                              /* we just want to trigger write , no wait for read*/
                              cl_commlib_trigger(handle, 1);
                              break;
                           case CL_RW_THREAD:
                              /* we just want to trigger write , no wait for read*/
                              DPRINTF_LAYER(COMMD_LAYER, "trigger write thread");
                              cl_commlib_trigger_thread_event(handle->write_thread);
                              break;
                        }
                     }
                     DRETURN(CL_RETVAL_OK);
                  }
               }
            }
            /* unlock message list */
            received_list_lock.unlock();
         }
         received_queue_lock.unlock();
         messages_ready_lock.unlock();
         DPRINTF_LAYER(COMMD_LAYER, "got no message, but thought there should be one");

         /* cl_commlib_received is used together with cl_commlib_trigger.
            If the received message list is not empty the trigger does not
            sleep and if the desired message is not in the list this
            behaviour would cause the application to use 100% CPU. To
            prevent this we do the core part of the trigger and wait
            for the timeout or till a new message was received */
         if (cl_com_create_threads == CL_RW_THREAD) {
            handle->app_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
         }
      } else {
         messages_ready_lock.unlock();

         /* return if there are no connections in list */
         /* check if it is possible to receive messages */
         if (!handle->service_provider) {
            ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
            if (handle->send_message_queue->empty(send_queue_lock)) {
               ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
               if (handle->connection_list->empty(connection_list_lock)) {
                  leave_reason = CL_RETVAL_CONNECTION_NOT_FOUND;
               }
            }
         }
      }

      if (response_impossible) {
         DPRINTF_LAYER(COMMD_LAYER, "peer sends no more messages, giving up waiting for response to message id %d",
                       (int) response_mid);
         DRETURN(CL_RETVAL_CONNECTION_GOING_DOWN);
      }

      if (synchron) {
         switch (cl_com_create_threads) {
            case CL_NO_THREAD:
               cl_commlib_trigger(handle, 1);
               break;
            case CL_RW_THREAD:
               cl_commlib_trigger_thread_event(handle->read_thread);
               return_value = handle->app_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);

               if (return_value == CL_RETVAL_CONDITION_WAIT_TIMEOUT) {
                  DPRINTF_LAYER(COMMD_LAYER, "APPLICATION GOT CONDITION WAIT TIMEOUT");
               }
               // CS-1740: leaving the loop on a trigger without new messages would break drmaa
               break;
         }
         /* at this point the handle->connection_list must be unlocked */
         if (leave_reason == CL_RETVAL_CONNECTION_NOT_FOUND) {
            /*
             *  we are no service provider AND we have no connection !
             *  we can't wait for a (possible) new connection, so we return immediately
             */
            DRETURN(leave_reason);
         }
         gettimeofday(&now, nullptr);
         if (now.tv_sec > my_timeout) {
            DRETURN(CL_RETVAL_SYNC_RECEIVE_TIMEOUT);
         }
      }
   } while (synchron && !cl_com_get_ignore_timeouts_flag());
   /*
    * when leave_reason is CL_RETVAL_CONNECTION_NOT_FOUND the connection list
    * is empty return this as indication for an error otherwise return
    * CL_RETVAL_NO_MESSAGE to indicate that there is no message available
    */

   if (leave_reason == CL_RETVAL_OK) {
      DRETURN(CL_RETVAL_NO_MESSAGE);
   }

   DRETURN(leave_reason);
}

/** @brief Find endpoints matching a pattern
 *
 * An endpoint matches when its component id is `component_id` (if that is > 0), or its component name is
 * `component_name`, or its host compares equal to the resolved `un_resolved_hostname`. The connections of the handle
 * are searched first, under the connection list lock; unless `only_connected` is set, the known endpoints follow,
 * taken as a copy of the global endpoint list. An endpoint found twice is reported once, with the data of the known
 * endpoint.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller, may be nullptr
 * @param component_name name of the peer component, e.g. `"qmaster"`, may be nullptr
 * @param component_id id of the peer component, 0 for any
 * @param only_connected skip endpoints that are merely known
 * @param matches receives the matches in the order they were found; it is cleared first
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_search_endpoint(cl_com_handle_t *handle,
                               const char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                               bool only_connected,
                               std::vector<ocs::comm::EndpointEntry> &matches) {
   DENTER(COMMD_LAYER);
   std::string resolved_hostname;

   matches.clear();
   if (handle == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (un_resolved_hostname != nullptr) {
      const int retval =
         ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &resolved_hostname, nullptr, nullptr, nullptr);
      if (retval != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "could not resolve host %s", ocs::uti::or_null(un_resolved_hostname));
         DRETURN(retval);
      }
   }

   struct timeval now{};
   gettimeofday(&now, nullptr);
   ocs::comm::EndpointList found;

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   for (const ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
      const cl_com_endpoint_t *remote = connection->remote.get();
      if (remote != nullptr) {
         const bool matching = (component_id > 0 && remote->comp_id == component_id) ||
                               (component_name != nullptr &&
                                strcasecmp(remote->comp_name.c_str(), component_name) == 0) ||
                               (!resolved_hostname.empty() &&
                                ocs::comm::HostResolve::compare(resolved_hostname.c_str(),
                                                                remote->comp_host.c_str()) == CL_RETVAL_OK);
         if (matching) {
            found.define(*remote, 0, connection->auto_close_type, false, now.tv_sec);
         }
      }
   }
   connection_list_lock.unlock();

   if (!only_connected) {
      /* also search in known endpoint list for matching connections */
      if (const ocs::comm::EndpointList *global_endpoint_list = cl_com_get_endpoint_list();
          global_endpoint_list != nullptr) {
         for (const ocs::comm::EndpointEntry &known : global_endpoint_list->entries()) {
            const bool matching = (component_id > 0 && known.comp_id == component_id) ||
                                  (component_name != nullptr && known.comp_name == component_name) ||
                                  (!resolved_hostname.empty() &&
                                   ocs::comm::HostResolve::compare(resolved_hostname.c_str(),
                                                                   known.comp_host.c_str()) == CL_RETVAL_OK);
            if (matching) {
               found.define(known, now.tv_sec);
            }
         }
      }
   }
   matches = found.entries();
   DRETURN(CL_RETVAL_OK);
}

/**
 * @brief Queue a protocol message (AM, CCM, SIM, SIRM, CCRM) on this connection
 *
 * The send message list of the connection is locked here.
 *
 * @param payload the text of the message; taken over; empty if its writer could not format it
 * @param df the data format of the message, e.g. #CL_MIH_DF_AM
 * @param mid receives the id of the message, may be nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_UNKNOWN for an empty payload, else a `CL_RETVAL_*` code; nothing is
 *         queued then
 */
int
ocs::comm::Connection::send_protocol_message(ocs::ByteBuffer &&payload, const cl_xml_mih_data_format_t df,
                                             unsigned long *mid) {
   if (payload.empty()) {
      return CL_RETVAL_UNKNOWN;
   }
   cl_com_message_t *protocol_message = nullptr;
   int ret_val = cl_com_setup_message(&protocol_message, this, std::move(payload), CL_MIH_MAT_NAK, 0, 0);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }
   protocol_message->message_df = df;
   if (mid != nullptr) {
      *mid = protocol_message->message_id;
   }
   cl_message_list_append_send_locking(this, protocol_message);
   return CL_RETVAL_OK;
}

/**
 * @brief Acknowledge a received message (AM)
 *
 * The connection list is locked by the caller.
 *
 * @param message the message to acknowledge
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::send_ack_message(const cl_com_message_t *message) {
   if (message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::comm::AckMessage ack;
   ack.mid = message->message_id;
   auto payload = ack.format();
   DPRINTF_LAYER(COMMD_LAYER, "sending ack for message= %d", (int) message->message_id);
   return send_protocol_message(std::move(payload), CL_MIH_DF_AM, nullptr);
}

/**
 * @brief Ask the peer to close the connection (CCM)
 *
 * The connection list is locked by the caller.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::send_ccm_message() {
   auto payload = ocs::comm::CloseRequest{}.format();
   DPRINTF_LAYER(COMMD_LAYER, "sending connection close message");
   return send_protocol_message(std::move(payload), CL_MIH_DF_CCM, nullptr);
}

/**
 * @brief Ask the peer for its status (SIM)
 *
 * The connection list is locked by the caller.
 *
 * @param mid receives the id of the message, to match the answer; may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::send_sim_message(unsigned long *mid) {
   auto payload = ocs::comm::StatusInfoRequest{}.format();
   DPRINTF_LAYER(COMMD_LAYER, "sending information message (SIM)");
   return send_protocol_message(std::move(payload), CL_MIH_DF_SIM, mid);
}

/**
 * @brief Answer a status request (SIRM)
 *
 * The connection list is locked by the caller.
 *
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
int
ocs::comm::Connection::send_sirm_message(const cl_com_message_t *message, const unsigned long starttime,
                                         const unsigned long runtime, const unsigned long buffered_read_messages,
                                         const unsigned long buffered_write_messages,
                                         const unsigned long connection_count, const unsigned long application_status,
                                         const char *infotext) {
   if (message == nullptr || infotext == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ocs::comm::StatusInfo sirm;
   sirm.mid = message->message_id;
   sirm.starttime = starttime;
   sirm.runtime = runtime;
   sirm.application_messages_brm = buffered_read_messages;
   sirm.application_messages_bwm = buffered_write_messages;
   sirm.application_connections_noc = connection_count;
   sirm.application_status = application_status;
   sirm.info = infotext;

   ocs::ByteBuffer payload;
   const int ret_val = sirm.format(payload);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   DPRINTF_LAYER(COMMD_LAYER, "sending SIRM for message= %d", (int) message->message_id);
   return send_protocol_message(std::move(payload), CL_MIH_DF_SIRM, nullptr);
}

/**
 * @brief Confirm the close of a connection (CCRM)
 *
 * The connection list is locked by the caller.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::send_ccrm_message() {
   auto payload = ocs::comm::CloseResponse{}.format();
   DPRINTF_LAYER(COMMD_LAYER, "sending connection close response message (CCRM)");
   return send_protocol_message(std::move(payload), CL_MIH_DF_CCRM, nullptr);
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
 * @param do_block wait for the acknowledgement rather than reporting now; the message is marked as awaited and so
 *                 holds up the close of its connection until it is checked (CS-3458). A caller that polls without
 *                 blocking is not protected: a close by the peer between two polls drops an acknowledged message,
 *                 and the next poll reports #CL_RETVAL_CONNECTION_NOT_FOUND.
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_check_for_ack(cl_com_handle_t *handle, const char *un_resolved_hostname, const char *component_name,
                             unsigned long component_id, unsigned long mid, bool do_block) {
   int found_message = 0;
   int message_added = 0;
   ocs::comm::Connection *found = nullptr;
   ocs::comm::Connection *connection = nullptr;
   cl_com_message_t *message = nullptr;
   int return_value = CL_RETVAL_OK;
   std::string unique_hostname;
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
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }

   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   while (do_stop == 0) {
      found_message = 0;
      /* lock handle connection list */
      ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

      connection = nullptr;
      found = handle->connection_list->find(connection_list_lock, receiver);
      if (found != nullptr) {
         connection = found;

         /* check for message acknowledge */
         ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
         const ocs::comm::MessageList::Messages &sent = connection->send_message_list->messages(send_list_lock);
         // the walk ends with the removal of a message (it returns), so the list is not changed under it
         for (auto it = sent.begin(); it != sent.end() && found_message == 0; ++it) {
            message = *it;
            if (message->message_id == mid) {
               /* found message */
               found_message = 1;
               if (do_block) {
                  // a waiting thread keeps the message from being dropped with a closing connection (CS-3458)
                  message->message_ack_awaited = true;
               }
               if (message->message_ack_flag == 1) {
                  cl_message_list_remove_send(connection, send_list_lock, message);
                  cl_com_free_message(&message);
                  send_list_lock.unlock();

                  if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
                     message_added = 1;
                  }

                  connection_list_lock.unlock();
                  DPRINTF_LAYER(COMMD_LAYER, "got message acknowledge: %d", (int) mid);
                  if (message_added) {
                     switch (cl_com_create_threads) {
                        case CL_NO_THREAD:
                           DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger(handle, 1);
                           break;
                        case CL_RW_THREAD:
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger_thread_event(handle->write_thread);
                           break;
                     }
                  }

                  return CL_RETVAL_OK;
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "message is not acknowledged: %d", (int) mid);
               }
            }
         }
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "can't find connection to: %s", unique_hostname.c_str());
         connection_list_lock.unlock();
         return CL_RETVAL_CONNECTION_NOT_FOUND;
      }
      connection_list_lock.unlock();

      if (found_message == 0) {
         DPRINTF_LAYER(COMMD_LAYER, "message not found or removed because of ack timeout %d", (int) mid);
         return CL_RETVAL_MESSAGE_ACK_ERROR; /* message not found or removed because of ack timeout */
      }

      if (do_block) {
         switch (cl_com_create_threads) {
            case CL_NO_THREAD:
               DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
               cl_commlib_trigger(handle, 1);
               break;
            case CL_RW_THREAD:
               handle->read_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
               break;
         } /* switch */
      } else {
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
   DENTER(COMMD_LAYER);

   int ret_val = CL_RETVAL_UNKNOWN;
   std::string unique_hostname;
   struct in_addr in_addr;
   ocs::comm::Connection *found = nullptr;
   ocs::comm::Connection *connection = nullptr;
   ocs::comm::Connection *new_con = nullptr;
   cl_com_endpoint_t *remote_endpoint = nullptr;
   cl_com_endpoint_t *local_endpoint = nullptr;

   cl_commlib_check_callback_functions();

   /* check endpoint parameters: un_resolved_hostname , component_name and component_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      DRETURN(CL_RETVAL_UNKNOWN_ENDPOINT);
   }

   DPRINTF_LAYER(COMMD_LAYER, "open host           : %s", ocs::uti::or_null(un_resolved_hostname));
   DPRINTF_LAYER(COMMD_LAYER, "open component_name : %s", ocs::uti::or_null(component_name));
   DPRINTF_LAYER(COMMD_LAYER, "open component_id   : %d", (int) component_id);

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      DRETURN(CL_RETVAL_HANDLE_NOT_FOUND);
   }

   /* resolve hostname */
   ret_val = ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (ret_val != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(ret_val));
      DRETURN(ret_val);
   }

   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   /* lock handle mutex, because we don't want to allow more threads to create a new
      connection for the same receiver endpoint */
   ocs::uti::ScopedMutex connection_list_mutex_lock("connection_list_mutex", &handle->connection_list_mutex);

   /* lock handle connection list */
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   connection = nullptr;
   found = handle->connection_list->find(connection_list_lock, receiver);
   if (found != nullptr) {
      bool is_open = false;

      /*
       * There is already a connection to the client in the handle connection list. We
       * have to check if the connection is in a state where we can send messages to
       * the connected endpoint or if the connection is going down.
       */
      connection = found;

      /*
       * Normally once a connection was opened with ocs::comm::Connection::open() the connection
       * is not opened again with cl_commlib_open_connection(). This is not typical and might
       * be caused by a programming error. Therefore we log an error here ...
       */
      DPRINTF_LAYER(COMMD_LAYER, "connection state: %s", connection->state_name());
      DPRINTF_LAYER(COMMD_LAYER, "connection sub state: %s", connection->sub_state_name());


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
                  DPRINTF_LAYER(COMMD_LAYER, "unexpected sub state");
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
         DPRINTF_LAYER(COMMD_LAYER, "connection is already open");
         ret_val = CL_RETVAL_OK;
      } else {
         /*
          * The connection is still in list, but will disappear soon.
          * Return error to the caller. The application will have
          * to reopen the connection once it is removed. This happens
          * when a client wants to disconnect (e.g. when a client is
          * going down).
          */
         DPRINTF_LAYER(COMMD_LAYER, "connection is already open, but going down");
         ret_val = CL_RETVAL_CONNECTION_GOING_DOWN;
      }

      connection_list_lock.unlock();
      DRETURN(ret_val);
   }
   connection_list_lock.unlock();

   /*
    * There is no connection to the endpoint in the connection list.
    * Create a new connection ...
    */
   DPRINTF_LAYER(COMMD_LAYER, "open new connection");

   ret_val = cl_com_setup_connection(handle, &new_con);
   if (ret_val != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "could not setup connection");
      ocs::comm::Connection::destroy(&new_con);
      DRETURN(ret_val);
   }

   /* now open connection to the endpoint */
   local_endpoint = cl_com_dup_endpoint(handle->local.get());
   remote_endpoint = cl_com_create_endpoint(unique_hostname.c_str(), component_name, component_id, &in_addr);

   ret_val = new_con->open(handle->open_connection_timeout, remote_endpoint, local_endpoint);

   cl_com_free_endpoint(&remote_endpoint);
   cl_com_free_endpoint(&local_endpoint);

   if (ret_val != CL_RETVAL_OK && ret_val != CL_RETVAL_UNCOMPLETE_WRITE) {
      DPRINTF_LAYER(COMMD_LAYER, "could not open connection");
      ocs::comm::Connection::destroy(&new_con);

      DRETURN(ret_val);
   }
   new_con->handler = handle;


   /* lock connection list */
   connection_list_lock.lock();

   /* Check if this connection is unique */
   found = handle->connection_list->find(connection_list_lock, receiver);

   if (found == nullptr) {
      /* endpoint is unique, add it to connection list */
      ret_val = handle->connection_list->append(connection_list_lock, new_con);
      connection_list_lock.unlock();
      if (ret_val != CL_RETVAL_OK) {
         // not in the list, so nothing else frees the connection (CS-3347)
         DPRINTF_LAYER(COMMD_LAYER, "can't add opened connection into connection list: %s",
                       ocs::comm::error_text(ret_val));
         ocs::comm::Connection::destroy(&new_con);

         DRETURN(ret_val);
      }
   } else {
      if (found->connection_state != CL_CLOSING) {
         DPRINTF_LAYER(COMMD_LAYER, "try to open connection to already connected endpoint");

         connection_list_lock.unlock();
         ocs::comm::Connection::destroy(&new_con);

         DRETURN(CL_RETVAL_OK);
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "client not unique error, can't add opened connection into connection list");
         connection_list_lock.unlock();
         ocs::comm::Connection::destroy(&new_con);

         DRETURN(CL_RETVAL_ENDPOINT_NOT_UNIQUE);
      }
   }

   DPRINTF_LAYER(COMMD_LAYER, "new connection created");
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
         cl_commlib_trigger_thread_event(handle->write_thread);
         cl_commlib_trigger_thread_event(handle->read_thread);
         break;
   }
   DRETURN(ret_val);
}

/** @brief Close the connection to a peer
 *
 * The send message queue, the connection list, the messages ready mutex, the received message queue and the
 * received message list of the connection are held by scoped guards only around the regions that use them, taken
 * in the order of @ref commlib_lock_order; none of them is held while the function waits for the removal of the
 * connection.
 *
 * @param handle the handle
 * @param un_resolved_hostname host of the peer, as written by the caller
 * @param component_name name of the peer component, e.g. `"qmaster"`
 * @param component_id id of the peer component
 * @param return_for_messages refuse to close while messages are unread
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_commlib_close_connection(cl_com_handle_t *handle, const char *un_resolved_hostname, const char *component_name,
                                unsigned long component_id, bool return_for_messages) {
   DENTER(COMMD_LAYER);
   int closed = 0;
   int return_value = CL_RETVAL_OK;
   bool trigger_write = false;
   std::string unique_hostname;
   struct in_addr in_addr;
   ocs::comm::Connection *found = nullptr;
   ocs::comm::Connection *connection = nullptr;

   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      DRETURN(CL_RETVAL_HANDLE_NOT_FOUND);
   }
   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      DRETURN(CL_RETVAL_UNKNOWN_ENDPOINT);
   }
   /* resolve hostname */
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(return_value));
      DRETURN(return_value);
   }
   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   /* flush send message queue */
   ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
   ocs_commlib_flush_send_queue(handle, send_queue_lock, true);
   send_queue_lock.unlock();


   /* lock handle connection list */
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

   connection = nullptr;
   found = handle->connection_list->find(connection_list_lock, receiver);
   if (found != nullptr) {
      connection = found;
      // the messages that become ready until the connection is gone are deleted with it, whatever state the
      // connection is in (CS-3627)
      connection->discard_unread_on_close = !return_for_messages;
      if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
         if (connection->connection_state == CL_CONNECTED &&
             connection->connection_sub_state == CL_COM_WORK) {
            connection->send_ccm_message();
            trigger_write = true;
            connection->connection_sub_state = CL_COM_SENDING_CCM;
            DPRINTF_LAYER(COMMD_LAYER, "closing connection to host: %s", connection->remote->comp_host.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "component name: %s", connection->remote->comp_name.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) connection->remote->comp_id);
            closed = 1;
         }
      } else if (connection->data_flow_type == CL_CM_CT_STREAM) {
         DPRINTF_LAYER(COMMD_LAYER, "closing stream connection");
         DPRINTF_LAYER(COMMD_LAYER, "closing connection to host: %s", connection->remote->comp_host.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "component name: %s", connection->remote->comp_name.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "component id: %d", (int) connection->remote->comp_id);
         connection->connection_state = CL_CLOSING;
         connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
         closed = 1;
      }
   }

   connection_list_lock.unlock();

   if (trigger_write) {
      switch (cl_com_create_threads) {
         case CL_NO_THREAD: {
            DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger(handle, 1);
            break;
         }
         case CL_RW_THREAD: {
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger_thread_event(handle->write_thread);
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
         connection_list_lock.lock();

         found = handle->connection_list->find(connection_list_lock, receiver);
         if (found != nullptr) {
            connection = found;
            connection_removed = false;

            // lock order (see @ref commlib_lock_order): the messages ready mutex and the received message queue
            // before the received message list, as in cl_commlib_receive_message() (CS-3425)
            ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
            const ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
            const ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
            const ocs::comm::MessageList::Messages &received =
               connection->received_message_list->messages(received_list_lock);
            // the iterator moves on before its message is removed; removing a message leaves the others in place
            for (auto it = received.begin(); it != received.end();) {
               cl_com_message_t *message = *it;
               ++it;
               if (message->message_state == CL_MS_READY) {
                  /* there are messages in ready to deliver state for this connection */
                  if (return_for_messages) {
                     do_return_after_trigger = true;
                     break;
                  }
                  /* remove message from received message list*/
                  cl_message_list_remove_receive(connection, received_list_lock, message);

                  /* decrease counter for ready messages */
                  handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                  handle->received_message_queue->remove_first(received_queue_lock, connection);

                  /* delete message */
                  cl_com_free_message(&message);
               }
            }
         }
         connection_list_lock.unlock();

         if (!connection_removed) {
            switch (cl_com_create_threads) {
               case CL_NO_THREAD:
                  DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
                  cl_commlib_trigger(handle, 1);
                  break;
               case CL_RW_THREAD:
                  /* we just want to trigger write , no wait for read*/
                  handle->read_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
                  break;
            }
         }
         if (do_return_after_trigger) {
            DRETURN(CL_RETVAL_MESSAGE_IN_BUFFER);
         }
      }
      DRETURN(CL_RETVAL_OK);
   }
   DRETURN(CL_RETVAL_CONNECTION_NOT_FOUND);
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
 * @param status must be empty; receives the peer's answer, an ocs::comm::StatusInfo the caller owns
 * @param[out] connection_serial receives the serial of the connection the commlib found for the peer: the one the
 *             SIM was queued on, also when the wait for the answer failed afterwards, or the one that did not take
 *             it; 0 when no connection was found. May be nullptr. See cl_com_connection_refused_not_ready()
 *             (CS-3522)
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no handle or a set @p status, else a `CL_RETVAL_*` code
 */
int cl_commlib_get_endpoint_status(cl_com_handle_t *handle, char *un_resolved_hostname,
                                   const char *component_name, unsigned long component_id,
                                   std::unique_ptr<ocs::comm::StatusInfo> &status, uint64_t *connection_serial) {
   DENTER(COMMD_LAYER);
   ocs::comm::Connection *connection = nullptr;
   ocs::comm::Connection *found = nullptr;
   int new_message_added = 0;
   unsigned long my_mid = 0;
   int return_value = CL_RETVAL_OK;
   std::string unique_hostname;
   struct in_addr in_addr;
   int found_message = 0;
   int do_stop = 0;

   cl_com_message_t *message = nullptr;

   if (connection_serial != nullptr) {
      *connection_serial = 0;
   }
   cl_commlib_check_callback_functions();

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      DRETURN(CL_RETVAL_UNKNOWN_ENDPOINT);
   }

   if (status != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "expected empty status pointer address");
      DRETURN(CL_RETVAL_PARAMS);
   }

   DPRINTF_LAYER(COMMD_LAYER, "ping \"%s/%s/%d\"", ocs::uti::or_null(un_resolved_hostname),
                 ocs::uti::or_null(component_name), (int) component_id);

   /* resolve hostname */
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(return_value));
      DRETURN(return_value);
   }

   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   return_value = cl_commlib_append_message_to_connection(handle, unique_hostname.c_str(), component_name, component_id,
                                                          in_addr,
                                                          CL_MIH_MAT_UNDEFINED, ocs::ByteBuffer{},
                                                          0, 0, &my_mid, false, connection_serial);
   /* we return as fast as possible with error */
   if (return_value != CL_RETVAL_OK) {
      DRETURN(return_value);
   }

   switch (cl_com_create_threads) {
      case CL_NO_THREAD:
         DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
         /* trigger write */
         cl_commlib_trigger(handle, 1);
         break;
      case CL_RW_THREAD:
         /* we just want to trigger write , no wait for read*/
         cl_commlib_trigger_thread_event(handle->write_thread);
         break;
   }

   DPRINTF_LAYER(COMMD_LAYER, "waiting for SIRM with id %d", (int) my_mid);
   /* TODO (NEW): Check if we can use the function cl_commlib_check_for_ack() to wait for the acknowledge message */
   while (do_stop == 0) {
      found_message = 0;
      /* lock handle connection list */
      ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();

      found = handle->connection_list->find(connection_list_lock, receiver);
      if (found != nullptr) {
         connection = found;
         /* check for message acknowledge */
         ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
         const ocs::comm::MessageList::Messages &sent = connection->send_message_list->messages(send_list_lock);
         // the walk ends with the removal of a message (it returns), so the list is not changed under it
         for (auto it = sent.begin(); it != sent.end() && found_message == 0; ++it) {
            message = *it;
            if (message->message_id == my_mid) {
               /* found message */
               found_message = 1;
               if (message->message_sirm != nullptr) {
                  cl_message_list_remove_send(connection, send_list_lock, message);
                  status = std::move(message->message_sirm);
                  cl_com_free_message(&message);
                  send_list_lock.unlock();

                  if (cl_com_handle_ccm_process(connection) == CL_RETVAL_OK) {
                     new_message_added = 1;
                  }

                  connection_list_lock.unlock();
                  DPRINTF_LAYER(COMMD_LAYER, "got SIRM for SIM with id: %d", (int) my_mid);
                  if (new_message_added) {
                     switch (cl_com_create_threads) {
                        case CL_NO_THREAD:
                           DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger(handle, 1);
                           break;
                        case CL_RW_THREAD:
                           /* we just want to trigger write , no wait for read*/
                           cl_commlib_trigger_thread_event(handle->write_thread);
                           break;
                     }
                  }
                  DRETURN(CL_RETVAL_OK);
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "still no SRIM for SIM with id %d", (int) my_mid);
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

                     DPRINTF_LAYER(COMMD_LAYER, "SIM not send - checking message insert time %d", (int) my_mid);
                     timeout_time = (message->message_insert_time).tv_sec + connection->handler->acknowledge_timeout;
                     if (timeout_time <= now.tv_sec) {
                        found_message = 2;
                     }
                  }
               }
            }
         }
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "no connection FOUND");
         connection_list_lock.unlock();
         DRETURN(CL_RETVAL_CONNECTION_NOT_FOUND);
      }
      connection_list_lock.unlock();

      if (found_message == 0) {
         DPRINTF_LAYER(COMMD_LAYER, "SIM not found or removed because of SIRM ack timeout - msg_id was %d",
                       (int) my_mid);
         DRETURN(CL_RETVAL_MESSAGE_ACK_ERROR); /* message not found or removed because of ack timeout */
      } else if (found_message == 2) {
         DPRINTF_LAYER(COMMD_LAYER, "cannot send SIM - ack timeout reached - msg_id was %d", (int) my_mid);
         DRETURN(CL_RETVAL_SEND_TIMEOUT);
      }

      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            handle->read_condition->wait(handle->select_sec_timeout, handle->select_usec_timeout);
            break;
      }
   } /* while(1) */
   DRETURN(CL_RETVAL_UNKNOWN);
}

/**
 * @brief Add a message, or a SIM, to the send message list of the connection to an endpoint
 *
 * The connection list is locked by a scoped guard. If there is no connection to the endpoint yet, the lock is
 * released, the connection is opened with cl_commlib_open_connection() and the list is locked again.
 *
 * The connection is looked up with an ocs::comm::EndpointKey on the stack, which views the names: a send copies
 * no name.
 *
 * @param handle the handle
 * @param comp_host the resolved host of the receiver
 * @param comp_name the component name of the receiver
 * @param comp_id the component id of the receiver
 * @param addr the resolved address of the receiver's host
 * @param ack_type the acknowledge type of the message; CL_MIH_MAT_UNDEFINED sends a SIM
 * @param payload the message data, empty for a SIM; moved into the message once it is set up, left untouched if
 *        nothing was set up
 * @param response_mid the id of the message this one answers, or 0
 * @param tag the message tag
 * @param mid receives the id of the new message, may be nullptr
 * @param ack_awaited the caller waits for the acknowledgement of the message: it holds up the close of the
 *        connection until it is checked (CS-3458)
 * @param[out] connection_serial receives the serial of the connection found for the endpoint, under the same lock
 *             the message is queued under: on #CL_RETVAL_OK the connection the message is queued on, on an error
 *             the one that did not take it; 0 when no connection was found. May be nullptr (CS-3522)
 * @return CL_RETVAL_OK, CL_RETVAL_SEND_ERROR if the connection does not accept messages, else a `CL_RETVAL_*` code
 */
static int cl_commlib_append_message_to_connection(cl_com_handle_t *handle,
                                                   const char *comp_host,
                                                   const char *comp_name,
                                                   const unsigned long comp_id,
                                                   const struct in_addr &addr,
                                                   const cl_xml_ack_type_t ack_type,
                                                   ocs::ByteBuffer &&payload,
                                                   const unsigned long response_mid,
                                                   const unsigned long tag,
                                                   unsigned long *mid,
                                                   const bool ack_awaited,
                                                   uint64_t *connection_serial) {

   ocs::comm::Connection *connection = nullptr;
   ocs::comm::Connection *found = nullptr;
   cl_com_message_t *message = nullptr;
   int return_value = CL_RETVAL_OK;
   int message_type = 0; /* 0 = standard message , 1 = SIM message */

   if (ack_type == CL_MIH_MAT_UNDEFINED) {
      /* If ack_type == CL_MIH_MAT_UNDEFINED we send a SIM to the endpoint */
      if (!payload.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }
      message_type = 1;
   } else {
      if (payload.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }
      message_type = 0;
   }

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   if (comp_host == nullptr || comp_name == nullptr || comp_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      return CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   if (handle->do_shutdown.load(std::memory_order_acquire) != 0) {
      DPRINTF_LAYER(COMMD_LAYER, "handle is going down, don't send message");
      return CL_RETVAL_HANDLE_SHUTDOWN_IN_PROGRESS;
   }

   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey endpoint = ocs_commlib_endpoint_key(key_buffer, comp_host, comp_name, comp_id, addr);

   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   found = handle->connection_list->find(connection_list_lock, endpoint);
   if (found == nullptr) {
      /*
       * This code only is executed when the message
       * was NOT added to the connection
       */
      connection_list_lock.unlock();
      DPRINTF_LAYER(COMMD_LAYER, "cannot add message - will open connection to: \"%s/%s/%d\"",
                    ocs::uti::or_null(comp_host), ocs::uti::or_null(comp_name), (int) comp_id);

      /* (re)open connection and try to add message again (only one try) */
      /* TODO (NEW): We might want to handle over a flag if open connection should lock the list, because we already have the lock */
      return_value = cl_commlib_open_connection(handle, comp_host, comp_name, comp_id);
      if (return_value != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_open_connection() returned: %s", ocs::comm::error_text(return_value));
         DPRINTF_LAYER(COMMD_LAYER, "cannot open connection to: \"%s/%s/%d\"", ocs::uti::or_null(comp_host),
                       ocs::uti::or_null(comp_name), (int) comp_id);
         return return_value;
      }

      connection_list_lock.lock();
      found = handle->connection_list->find(connection_list_lock, endpoint);
      /* we cannot send the message */
      if (found == nullptr) {
         /* we can not open the connection, return send error */
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMD_LAYER, "cannot get connection pointer for: \"%s/%s/%d\"", ocs::uti::or_null(comp_host),
                       ocs::uti::or_null(comp_name), (int) comp_id);
         return CL_RETVAL_SEND_ERROR;
      }
   }

   connection = found;
   if (connection_serial != nullptr) {
      *connection_serial = connection->serial;
   }

   /*
    * If message shall be sent to a client without access, don't send a message to it
    */
   if (connection->was_accepted &&
       connection->crm_state != CL_CRM_CS_UNDEFINED &&
       connection->crm_state != CL_CRM_CS_CONNECTED) {
      DPRINTF_LAYER(COMMD_LAYER, "ignore connection in unexpected connection state: \"%s/%s/%d\"",
                    connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                    (int) connection->remote->comp_id);
      return CL_RETVAL_SEND_ERROR;
   }

   if (connection->connection_state == CL_CLOSING) {
      /*
        * Connection is in closing state
        * we will not send new messages to the client
        */
      DPRINTF_LAYER(COMMD_LAYER, "connection is closing - will not send new messages to: \"%s/%s/%d\"",
                    connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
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
            DPRINTF_LAYER(COMMD_LAYER, "wait for CCRM - will not send new messages to: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_SENDING_CCRM: {
            /*
              * If we are sending a CCRM we
              * we will not send new messages to the client
              */
            DPRINTF_LAYER(COMMD_LAYER, "sending CCRM - will not send new messages to: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_DONE: {
            /*
              * Connection is not in work state anymore
              * we will not send new messages to the client
              */
            DPRINTF_LAYER(COMMD_LAYER, "connection is removed - will not send new messages to: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         case CL_COM_SENDING_CCM: {
            /*
              * If we are sending ccm message to a client
              *  message we will not send new messages to the client
              */
            DPRINTF_LAYER(COMMD_LAYER, "sending a CCM - will not send new messages to: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
            return CL_RETVAL_SEND_ERROR;
         }
         default: {
            DPRINTF_LAYER(COMMD_LAYER, "unexpected CL_CONNECTED sub state for client: \"%s/%s/%d\"",
                          connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                          (int) connection->remote->comp_id);
            return CL_RETVAL_UNKNOWN;
         }
      }
   }

   /*
    * If there is a response mid we check if it is a valid one
    */
   if (response_mid > 0 && response_mid > connection->last_received_message_id) {
      DPRINTF_LAYER(COMMD_LAYER, "last_received_message_id: %d", (int) connection->last_received_message_id);
      DPRINTF_LAYER(COMMD_LAYER, "last_send_message_id    : %d", (int) connection->last_send_message_id);
      DPRINTF_LAYER(COMMD_LAYER, "response_mid to send    : %d", (int) response_mid);

      DPRINTF_LAYER(COMMD_LAYER, "Protocol error: haven't received such a high message id till now");
      return CL_RETVAL_PROTOCOL_ERROR;
   }

   /*
    * here we add the message to the connection
    */
   if (message_type == 0) {
      /*
       * Adding standard message to connection
       */
      DPRINTF_LAYER(COMMD_LAYER, "sending application message to: \"%s/%s/%d\"", connection->remote->comp_host.c_str(),
                    connection->remote->comp_name.c_str(), (int) connection->remote->comp_id);

      /* Setup message object */
      return_value = cl_com_setup_message(&message, connection, std::move(payload), ack_type, response_mid, tag);
      if (return_value != CL_RETVAL_OK) {
         return return_value;
      }

      /* If caller is interested in message id set it! Read before the message is queued and may be sent */
      if (mid != nullptr) {
         *mid = message->message_id;
      }
      // set before the message is queued, so that no acknowledgement can arrive before it
      message->message_ack_awaited = ack_awaited;

      /* Add message obj to message send list of connection */
      cl_message_list_append_send_locking(connection, message);
   } else if (message_type == 1) {
      /*
        * Adding SIM message
        */
      DPRINTF_LAYER(COMMD_LAYER, "sending SIM to: \"%s/%s/%d\"", connection->remote->comp_host.c_str(),
                    connection->remote->comp_name.c_str(), (int) connection->remote->comp_id);

      /* create sim message, add it to send message list, set mid */
      return_value = connection->send_sim_message(mid);
      if (return_value != CL_RETVAL_OK) {
         return return_value;
      }
   } else {
      /* This would be a programm error (unsupported message type in this function) */
      DPRINTF_LAYER(COMMD_LAYER, "unknown message type used: %d", message_type);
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
 * @param response_mid the message id this one answers, or 0; an answer to #CL_DEFINE_PARKED_MESSAGE_ID, a message
 *                    of a closed connection, is dropped and #CL_RETVAL_OK returned (CS-3627)
 * @param tag         the application's own tag, passed through untouched
 * @param wait_for_ack block until the acknowledgement arrives
 * @param[out] connection_serial receives the serial of the connection the message was queued on; when the message
 *             was not queued (@p queued false), of the connection the commlib found but that did not take it.
 *             0 when no connection was found or the message went into the send queue of the handle (no @p mid,
 *             no @p wait_for_ack, commlib threads), where no connection is chosen yet. May be nullptr.
 *             See cl_com_connection_refused_not_ready() (CS-3522)
 * @param[out] queued receives true once the message is in the send list of a connection or in the send queue of
 *             the handle, false when the call failed before. With @p wait_for_ack an error can be returned for a
 *             queued message, when the acknowledgement does not arrive: the message may have been transmitted, and
 *             only a false @p queued proves it was not. May be nullptr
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
                            const bool wait_for_ack,
                            uint64_t *connection_serial,
                            bool *queued) {
   DENTER(COMMD_LAYER);
   if (connection_serial != nullptr) {
      *connection_serial = 0;
   }
   if (queued != nullptr) {
      *queued = false;
   }
   int return_value = CL_RETVAL_OK;
   std::string unique_hostname;
   struct in_addr in_addr;

   /*
    * Check callback functions a thread from application is calling this function.
    * This means that the thread is initialized in application context.
    */
   cl_commlib_check_callback_functions();

   /* check acknowledge method */
   if (ack_type == CL_MIH_MAT_UNDEFINED || payload.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_HANDLE_NOT_FOUND));
      DRETURN(CL_RETVAL_HANDLE_NOT_FOUND);
   }

   /* check endpoint parameters: un_resolved_hostname , componenet_name and componenet_id */
   if (un_resolved_hostname == nullptr || component_name == nullptr || component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_ENDPOINT));
      DRETURN(CL_RETVAL_UNKNOWN_ENDPOINT);
   }

   // from here on the payload is ours, also on an error: it is freed when help_data goes out of scope
   ocs::ByteBuffer help_data = std::move(payload);

   // an answer to a message the application took from a closed connection has nobody to go to: its message id
   // belongs to that connection and could match another request on a new connection of the same endpoint (CS-3627)
   if (response_mid == CL_DEFINE_PARKED_MESSAGE_ID) {
      DPRINTF_LAYER(COMMD_LAYER, "dropping the answer to a message of a closed connection to \"%s/%s/%d\"",
                    un_resolved_hostname, component_name, (int) component_id);
      if (mid != nullptr) {
         *mid = 0;
      }
      DRETURN(CL_RETVAL_OK);
   }

   /* resolve hostname */
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(return_value));
      DRETURN(return_value);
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
      DPRINTF_LAYER(COMMD_LAYER, "add message into send queue for: \"%s/%s/%d\"", unique_hostname.c_str(),
                    ocs::uti::or_null(component_name), (int) component_id);

      /* create endpoint structure */
      destination_endpoint = cl_com_create_endpoint(unique_hostname.c_str(), component_name, component_id, &in_addr);
      if (destination_endpoint == nullptr) {
         // the component name is too long, cl_com_create_endpoint() logged it
         DRETURN(CL_RETVAL_PARAMS);
      }
      // the entry owns the endpoint and the payload from here on
      ocs::comm::SendQueueEntry entry(destination_endpoint, ack_type, std::move(help_data), response_mid, tag);
      {
         const ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
         handle->send_message_queue->push(send_queue_lock, std::move(entry));
      }
      if (queued != nullptr) {
         *queued = true;
      }
      /* trigger write thread. He can also add the messages to the send lists */
      cl_commlib_trigger_thread_event(handle->write_thread);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "add new message for: \"%s/%s/%d\"", unique_hostname.c_str(),
                    ocs::uti::or_null(component_name), (int) component_id);

      unsigned long my_mid = 0;
      return_value = cl_commlib_append_message_to_connection(handle, unique_hostname.c_str(), component_name,
                                                             component_id, in_addr, ack_type, std::move(help_data),
                                                             response_mid, tag, &my_mid,
                                                             wait_for_ack && ack_type != CL_MIH_MAT_NAK,
                                                             connection_serial);
      /* We return as fast as possible */
      if (return_value != CL_RETVAL_OK) {
         DRETURN(return_value);
      }
      // from here on an error, from waiting for the acknowledgement, is one of a queued message
      if (queued != nullptr) {
         *queued = true;
      }

      switch (cl_com_create_threads) {
         case CL_NO_THREAD:
            DPRINTF_LAYER(COMMD_LAYER, "no threads enabled");
            /* trigger write */
            cl_commlib_trigger(handle, 1);
            break;
         case CL_RW_THREAD:
            /* we just want to trigger write , no wait for read*/
            cl_commlib_trigger_thread_event(handle->write_thread);
            break;
      }

      if (mid != nullptr) {
         *mid = my_mid;
      }

      if (ack_type == CL_MIH_MAT_NAK) {
         DRETURN(CL_RETVAL_OK);
      }

      if (!wait_for_ack) {
         DRETURN(CL_RETVAL_OK);
      }

      DPRINTF_LAYER(COMMD_LAYER, "message acknowledge expected, waiting for ack %d", (int) my_mid);
      return_value =
         cl_commlib_check_for_ack(handle, unique_hostname.c_str(), component_name, component_id, my_mid, true);

   }
   DRETURN(return_value);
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
   DENTER(COMMD_LAYER);

   std::string unique_hostname;
   struct in_addr in_addr;
   int return_value;

   /* set time to 0 if endpoint not found, otherwise return last communication time */
   /* otherwise return error */
   if (message_time != nullptr) {
      *message_time = 0;
   }

   if (handle == nullptr || un_resolved_hostname == nullptr || component_name == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "component id 0 is not allowed");
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* resolve hostname */
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DRETURN(return_value);
   }

   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   return_value = CL_RETVAL_PARAMS;
   if (ocs::comm::EndpointList *endpoint_list = cl_com_get_endpoint_list(); endpoint_list != nullptr) {
      return_value = CL_RETVAL_UNKNOWN_ENDPOINT;
      if (const std::optional<ocs::comm::EndpointEntry> entry = endpoint_list->find(receiver); entry) {
         return_value = CL_RETVAL_OK;
         DPRINTF_LAYER(COMMD_LAYER, "found endpoint comp_host: %s", entry->comp_host.c_str());
         if (message_time != nullptr) {
            *message_time = entry->last_used;
         }
      }
   }
   if (message_time != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "host              : %s", unique_hostname.c_str());
      DPRINTF_LAYER(COMMD_LAYER, "component         : %s", ocs::uti::or_null(component_name));
      DPRINTF_LAYER(COMMD_LAYER, "last transfer time: %d", (int) *message_time);
   }

   DRETURN(return_value);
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
   DENTER(COMMD_LAYER);

   std::string unique_hostname;
   struct in_addr in_addr;
   int return_value = CL_RETVAL_UNKNOWN;
   ocs::comm::Connection *connection = nullptr;
   ocs::comm::Connection *found = nullptr;

   if (handle == nullptr || un_resolved_hostname == nullptr || component_name == nullptr || connect_time == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* set time to 0 if endpoint not found */
   *connect_time = 0;

   if (component_id == 0) {
      DPRINTF_LAYER(COMMD_LAYER, "component id 0 is not allowed");
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* resolve hostname */
   return_value =
      ocs::comm::HostResolve::cached_by_name(un_resolved_hostname, &unique_hostname, &in_addr, nullptr, nullptr);
   if (return_value != CL_RETVAL_OK) {
      DRETURN(return_value);
   }

   /* the key of the endpoint, a view of the names */
   ocs::comm::EndpointKeyBuffer key_buffer;
   const ocs::comm::EndpointKey receiver =
      ocs_commlib_endpoint_key(key_buffer, unique_hostname.c_str(), component_name, component_id, in_addr);

   ocs::uti::ScopedMutex connection_list_mutex_lock("connection_list_mutex", &handle->connection_list_mutex);
   ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
   connection = nullptr;
   found = handle->connection_list->find(connection_list_lock, receiver);
   if (found != nullptr) {
      connection = found;
      if (connection->connection_state == CL_CONNECTED &&
          connection->connection_sub_state == CL_COM_WORK) {
         *connect_time = (unsigned long) (connection->connection_connect_time).tv_sec;
         return_value = CL_RETVAL_OK;
      }
   }
   connection_list_lock.unlock();
   connection_list_mutex_lock.unlock();

   DRETURN(return_value);
}

/** @brief Wake a handle thread out of its wait for an event
 *
 * The read and write thread pointers of a handle are nullptr when the handle runs without threads or its threads
 * are gone; such a trigger is ignored.
 *
 * @param thread the thread to wake, may be nullptr
 * @return nothing
 */
static void cl_commlib_trigger_thread_event(ocs::comm::Thread *thread) {
   if (thread != nullptr) {
      thread->trigger_event();
   }
}

/** @brief Main function of the commlib trigger thread, which does the periodic work such as the host list refresh
 *
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
static void *cl_com_trigger_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* set thread config data */
   if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   ret_val = CL_RETVAL_OK;
   if (ret_val != CL_RETVAL_OK) {
      do_exit = 1;
   }

   /* thread init done, trigger startup conditon variable*/
   thread_config->announce_startup();
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      thread_config->test_cancel();

      DPRINTF_LAYER(COMMD_LAYER, "trigger host list refresh ...");
      ocs::comm::HostResolve::refresh(cl_com_get_host_list().get());
      cl_com_endpoint_list_refresh(cl_com_get_endpoint_list());

      DPRINTF_LAYER(COMMD_LAYER, "wait for event ...");
      if ((ret_val = thread_config->wait_for_event(1, 0)) != CL_RETVAL_OK) {  /* nothing to do */
         switch (ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               DPRINTF_LAYER(COMMD_LAYER, "condition wait timeout");
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", ocs::comm::error_text(ret_val));
               do_exit = 1;
         }
      }
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}

/**
 * @brief Main function of the service thread of a handle
 *
 * Updates the statistics, serves the debug clients and cleans up the application message queue, then waits for
 * the next event. In debug builds (CL_DO_COMMLIB_DEBUG) the thread list is locked by a scoped guard while it is
 * checked for threads that did not reach a cancellation point for 15 seconds.
 *
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
static void *cl_com_handle_service_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   cl_com_handle_t *handle = nullptr;


   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* set thread config data */
   if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   /* get handle from thread_config */
   handle = (cl_com_handle_t *) thread_config->user_data();

   /* thread init done, trigger startup conditon variable*/
   thread_config->announce_startup();
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      thread_config->test_cancel();

#ifdef CL_DO_COMMLIB_DEBUG
                                                                                                                              {
         struct timeval now;

         gettimeofday(&now,nullptr);

         // under the list mutex, so that no thread is freed while it is looked at
         cl_com_thread_list->for_each([&now](const ocs::comm::Thread &thread) {
            if (thread.last_cancel_test_time().tv_sec + 15 < now.tv_sec) {
               DPRINTF_LAYER(COMMD_LAYER, "POSSIBLE DEADLOCK DETECTED (thread_list) => %s", thread.name().c_str());
            }
         });
      }
#endif /* CL_DO_COMMLIB_DEBUG */

      /* we don't want to force statistics update every one second */
      cl_commlib_calculate_statistic(handle, false, nullptr);
      /* ceck for debug clients */
      cl_commlib_handle_debug_clients(handle);
      /* do received message queue cleanup every second */

      /* check for message timeouts in application message queue */
      cl_commlib_app_message_queue_cleanup(handle);

      /* there is nothing to do, wait for events */
      DPRINTF_LAYER(COMMD_LAYER, "wait for event ...");
      if ((ret_val = thread_config->wait_for_event(handle->select_sec_timeout,
                                                   handle->select_usec_timeout)) != CL_RETVAL_OK) {
         switch (ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               DPRINTF_LAYER(COMMD_LAYER, "condition wait timeout");
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", ocs::comm::error_text(ret_val));
               do_exit = 1;
         }
      }
      thread_config->clear_events();
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");

   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}

/**
 * @brief Release the thread data of a read or write thread of a handle, with its `poll()` arrays
 * @param thread_config the settings of the thread; its user data is a #cl_com_thread_data_t made by
 *                      cl_com_create_handle(), or nullptr once released
 * @return nothing
 */
static void cl_thread_read_write_thread_cleanup_function(ocs::comm::Thread *thread_config) {
   if (thread_config != nullptr) {
      if (thread_config->user_data() != nullptr) {
         auto *thread_data = static_cast<cl_com_thread_data_t *>(thread_config->user_data());
         // releases the poll arrays with it; the handle is not owned, it is freed when the handle goes down
         ocs::uti::destroy(thread_data);
         thread_config->set_user_data(nullptr);
      }
      DPRINTF_LAYER(COMMD_LAYER, "thread user data cleanup done");
   }
}

/**
 * @brief Main function of the read thread of a handle
 *
 * Flushes the send message queue, polls the connections for reading and reads them. The send message queue and
 * the connection list are locked by scoped guards, each only during its part of a loop round.
 *
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
static void *cl_com_handle_read_thread(void *t_conf) {
   int ret_val = CL_RETVAL_OK;
   int return_value;
   int do_exit = 0;
   int wait_for_events = 1;
   int message_received = 0;
   int trigger_write_thread = 0;
   struct timeval now;
   cl_com_handle_t *handle = nullptr;
   cl_com_thread_data_t *thread_data = nullptr;
   ocs::comm::ConnectionPoll *connection_poll = nullptr;

   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* get handle from thread_config */
   thread_data = (cl_com_thread_data_t *) thread_config->user_data();
   handle = thread_data->handle;
   connection_poll = &thread_data->connection_poll;

   /* thread init */
   if (thread_config->announce_startup() != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "got no handle pointer! Exit ...");
      do_exit = 1;
   }

   /* ok, thread main */
   while (do_exit == 0) {
      wait_for_events = 1;
      trigger_write_thread = 0;
      message_received = 0;

      thread_config->test_cancel();

      /* check number of connections */
      cl_commlib_check_connection_count(handle);

      cl_connection_list_destroy_connections_to_close(handle);

      ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
      ocs_commlib_flush_send_queue(handle, send_queue_lock, false);
      send_queue_lock.unlock();

      ret_val = connection_poll->wait(handle, handle->select_sec_timeout, handle->select_usec_timeout,
                                      CL_R_SELECT);
      switch (ret_val) {
         case CL_RETVAL_SELECT_TIMEOUT:
            DPRINTF_LAYER(COMMD_LAYER, "got select timeout");
            wait_for_events = 0;
            break;
         case CL_RETVAL_SELECT_INTERRUPT:
            DPRINTF_LAYER(COMMD_LAYER, "got select interrupt");
            wait_for_events = 0;
            break;
         case CL_RETVAL_NO_SELECT_DESCRIPTORS:
            DPRINTF_LAYER(COMMD_LAYER, "no select descriptors");
            wait_for_events = 1;
            break;
         case CL_RETVAL_OK:
            /* do not wait for events, because we do select */
            wait_for_events = 0;
            break;
         default:
            DPRINTF_LAYER(COMMD_LAYER, "got error: %s", ocs::comm::error_text(ret_val));
            break;
      }


      ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
      /* read messages */
      gettimeofday(&now, nullptr);
      for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
         switch (connection->connection_state) {

            case CL_DISCONNECTED: {
               /* open connection if there are messages to send */
               if (connection->send_message_list->size() > 0) {
                  DPRINTF_LAYER(COMMD_LAYER, "setting connection state to CL_OPENING");
                  connection->connection_state = CL_OPENING;
               }
               break;
            }

            case CL_OPENING: {
               /* trigger connect */
               if (connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = connection->open(handle->open_connection_timeout, nullptr, nullptr);
                  if (return_value != CL_RETVAL_OK && return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                     DPRINTF_LAYER(COMMD_LAYER, "could not open connection: %s", ocs::comm::error_text(return_value));
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
                  if (return_value != CL_RETVAL_OK && cl_com_get_ignore_timeouts_flag()) {
                     DPRINTF_LAYER(COMMD_LAYER, "setting connection state to closing");
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               } else {
                  /* check timeouts */
                  if (connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->read_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection opening");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->write_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection opening");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_ACCEPTING: {
               int return_value;
               if (connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = connection->complete_accept(handle->open_connection_timeout);
                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        DPRINTF_LAYER(COMMD_LAYER, "connection accept error: %s", ocs::comm::error_text(return_value));
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     } else if (cl_com_get_ignore_timeouts_flag()) {
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     connection->connection_state = CL_CONNECTING;
                     connection->connection_sub_state = CL_COM_READ_INIT;
                     connection->data_read_flag = CL_COM_DATA_NOT_READY;
                  }
               } else {
                  /* check timeouts */
                  if (connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->read_buffer_timeout_time) {
                        DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->write_buffer_timeout_time) {
                        DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_CONNECTING: {
               if (connection->data_read_flag == CL_COM_DATA_READY) {
                  return_value = connection->complete_request(*handle->connection_list, connection_list_lock,
                                                              handle->open_connection_timeout, CL_R_SELECT);

                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        DPRINTF_LAYER(COMMD_LAYER, "connection establish error: %s",
                                      ocs::comm::error_text(return_value));
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     } else if (cl_com_get_ignore_timeouts_flag()) {
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (connection->connection_state == CL_CONNECTED) {
                     cl_commlib_finish_request_completeness(connection);
                     /* connection is now in connect state, do select before next reading */
                     connection->data_read_flag = CL_COM_DATA_NOT_READY;
                  }
               } else {
                  /* check timeouts */
                  if (connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->read_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection completion");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (connection->write_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->write_buffer_timeout_time ||
                         cl_com_get_ignore_timeouts_flag()) {
                        DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection completion");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
               }
               break;
            }

            case CL_CONNECTED: {

               /* check ack timeouts */
               return_value = cl_commlib_handle_connection_ack_timeouts(connection);

               if (connection->data_read_flag == CL_COM_DATA_READY &&
                   connection->connection_sub_state != CL_COM_DONE) {
                  return_value = cl_commlib_handle_connection_read(connection, connection_list_lock);
                  if (return_value != CL_RETVAL_OK) {
                     if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                         return_value != CL_RETVAL_SELECT_ERROR) {
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                        DPRINTF_LAYER(COMMD_LAYER, "read from connection: setting close flag! Reason: %s",
                                      ocs::comm::error_text(return_value));
                        std::string error_text;
                        ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                 connection->remote->comp_host.c_str(),
                                                 connection->remote->comp_name.c_str(),
                                                 connection->remote->comp_id);
                        cl_commlib_push_application_error(CL_LOG_ERROR, return_value, error_text.c_str());
                     } else if (cl_com_get_ignore_timeouts_flag() &&
                                !cl_com_close_handshake_pending(handle, connection)) {
                        // timeouts are ignored, but a partly read message does not close a
                        // connection whose close handshake is pending, see
                        // cl_com_close_handshake_pending(), it is closed after its close time
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  message_received = 1;
               } else {
                  /* check timeouts */
                  if (connection->read_buffer_timeout_time != 0) {
                     if (now.tv_sec >= connection->read_buffer_timeout_time) {
                        DPRINTF_LAYER(COMMD_LAYER, "connection read timeout");
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  }
                  if (connection->connection_sub_state == CL_COM_DONE &&
                      connection->data_read_flag == CL_COM_DATA_READY) {
                     DPRINTF_LAYER(COMMD_LAYER,
                                   "connection_sub_state is CL_COM_DONE - will not read from: \"%s/%s/%d\"",
                                   connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                                   (int) connection->remote->comp_id);
                  }
               }
               cl_com_handle_ccm_process(connection);
               break;
            }
            case CL_CLOSING: {
               /* This is for compiler warnings. Some compilers warn if not all enums are used in
                * a switch without default case */
               break;
            }
         } /* end of switch */

         if (connection->data_write_flag == CL_COM_DATA_READY) {
            /* there is data to write, trigger write thread */
            trigger_write_thread = 1;
         }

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
         ocs::comm::Connection *new_con = nullptr;
         handle->service_handler->accept(&new_con);
         if (new_con != nullptr) {
            /* got new connection request */
            new_con->handler = handle->service_handler->handler;
            DPRINTF_LAYER(COMMD_LAYER, "adding new client");
            gettimeofday(&now, nullptr);
            new_con->read_buffer_timeout_time = now.tv_sec + handle->open_connection_timeout;
            connection_list_lock.lock();
            const int append_ret = handle->connection_list->append(connection_list_lock, new_con);
            connection_list_lock.unlock();
            if (append_ret != CL_RETVAL_OK) {
               // not in the list, so nothing else closes the accepted connection (CS-3347)
               DPRINTF_LAYER(COMMD_LAYER, "can't add new client connection into connection list: %s",
                             ocs::comm::error_text(append_ret));
               ocs::comm::Connection::destroy(&new_con);
            }
            handle->statistic->new_connections = handle->statistic->new_connections + 1;
            new_con = nullptr;
         }
      }

      if (trigger_write_thread != 0) {
         cl_commlib_trigger_thread_event(handle->write_thread);
      }

      /* trigger threads which are waiting for read_condition when
         we will do a wait by itself (because we have no descriptors
         for reading) or when we have received a message */
      if (wait_for_events || message_received != 0) {
         if (handle->read_condition != nullptr) {
            handle->read_condition->trigger(true);
         }
         if (handle->app_condition != nullptr) {
            handle->app_condition->trigger(true);
         }

         /* if we have received a message which was no protocol message
            trigger application ( cl_commlib_receive_message() ) */
      }


      /* TODO: never wait for events here, use dummy pipe to wakeup read_select when
               a new connection is added, use select() to sleep */

      if (wait_for_events != 0) {
         if ((ret_val = thread_config->wait_for_event(handle->select_sec_timeout,
                                                      handle->select_usec_timeout)) != CL_RETVAL_OK) {
            switch (ret_val) {
               case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
                  DPRINTF_LAYER(COMMD_LAYER, "READ THREAD GOT CONDITION WAIT TIMEOUT");
                  break;
               default:
                  DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", ocs::comm::error_text(ret_val));
                  do_exit = 1;
            }
         }
         /* cleanup all trigger events */
         thread_config->clear_events();
      }
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");

   // a thread that ends without being cancelled frees its thread data here (CS-3468)
   cl_thread_read_write_thread_cleanup_function(thread_config);

   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}

/** @brief Answer a received connection close message (CCM) once no message holds up the close
 *
 * The connection list must be locked by the caller.
 *
 * @param connection the connection
 * @return the result of sending the CCRM, #CL_RETVAL_LIST_NOT_EMPTY while messages are pending,
 *         #CL_RETVAL_PARAMS for a nullptr connection, #CL_RETVAL_UNKNOWN when no CCM was received
 */
static int cl_com_handle_ccm_process(ocs::comm::Connection *connection) {
   /*
    * ATTENTION:
    * connection list must be locked from calling function
    */
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (connection->connection_state == CL_CONNECTED && connection->connection_sub_state == CL_COM_RECEIVED_CCM) {
      // an acknowledged message nobody checked does not hold up the CCRM (CS-3458)
      if (connection->send_message_list->size_holding_close() == 0 &&
          connection->received_message_list->size() == 0) {
         DPRINTF_LAYER(COMMD_LAYER, "no message holds up the close - sending ccrm ...");
         connection->connection_sub_state = CL_COM_SENDING_CCRM;
         return connection->send_ccrm_message();
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "waiting for empty message buffers before sending CCRM message ...");
         DPRINTF_LAYER(COMMD_LAYER, "receive buffer: %d", (int) connection->received_message_list->size());
         DPRINTF_LAYER(COMMD_LAYER, "send buffer   : %d", (int) connection->send_message_list->size_holding_close());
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
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
static void *cl_com_handle_write_thread(void *t_conf) {
   int return_value = CL_RETVAL_OK;
   int ret_val = CL_RETVAL_OK;
   int do_exit = 0;
   int wait_for_events = 1;
   struct timeval now;
   cl_com_handle_t *handle = nullptr;
   int trigger_read_thread = 0;
   cl_com_thread_data_t *thread_data = nullptr;
   ocs::comm::ConnectionPoll *connection_poll = nullptr;

   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* get handle from thread_config */
   thread_data = (cl_com_thread_data_t *) thread_config->user_data();
   handle = thread_data->handle;
   connection_poll = &thread_data->connection_poll;

   /* thread init */
   if (thread_config->announce_startup() != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "got no handle pointer! Exit ...");
      do_exit = 1;
   }

   /* ok, thread main */
   while (do_exit == 0) {
      trigger_read_thread = 0;
      thread_config->test_cancel();

      ocs::comm::SendMessageQueue::Lock send_queue_lock = handle->send_message_queue->lock();
      ocs_commlib_flush_send_queue(handle, send_queue_lock, false);
      send_queue_lock.unlock();


      /* do write select */
      ret_val = connection_poll->wait(handle, handle->select_sec_timeout, handle->select_usec_timeout,
                                      CL_W_SELECT);
      // locked only in the case CL_RETVAL_OK, declared here because a guard cannot be declared in an unbraced case
      auto connection_list_lock = handle->connection_list->lock(std::defer_lock);
      switch (ret_val) {
         case CL_RETVAL_SELECT_TIMEOUT:
            DPRINTF_LAYER(COMMD_LAYER, "write select timeout");
            wait_for_events = 0;
            break;
         case CL_RETVAL_SELECT_INTERRUPT:
            DPRINTF_LAYER(COMMD_LAYER, "select interrupt");
            wait_for_events = 0;
            break;
         case CL_RETVAL_NO_SELECT_DESCRIPTORS:
            DPRINTF_LAYER(COMMD_LAYER, "no descriptors to select");
            wait_for_events = 1;
            break;
         case CL_RETVAL_OK:
            wait_for_events = 1;
            connection_list_lock.lock();
            /* read messages */
            gettimeofday(&now, nullptr);
            for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
               switch (connection->connection_state) {
                  case CL_OPENING: {
                     /* trigger connect */
                     if (connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = connection->open(handle->open_connection_timeout, nullptr, nullptr);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_WRITE) {
                              DPRINTF_LAYER(COMMD_LAYER, "could not open connection: %s",
                                            ocs::comm::error_text(return_value));
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              DPRINTF_LAYER(COMMD_LAYER, "setting connection state to closing");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     } else {
                        /* check timeouts */
                        if (connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->read_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection opening");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->write_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection opening");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_ACCEPTING: {
                     int return_value;
                     if (connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = connection->complete_accept(handle->open_connection_timeout);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                               return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              DPRINTF_LAYER(COMMD_LAYER, "connection accept error: %s",
                                            ocs::comm::error_text(return_value));
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        } else {
                           connection->connection_state = CL_CONNECTING;
                           connection->connection_sub_state = CL_COM_READ_INIT;
                           connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                     } else {
                        /* check timeouts */
                        if (connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->read_buffer_timeout_time) {
                              DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->write_buffer_timeout_time) {
                              DPRINTF_LAYER(COMMD_LAYER, "accept timeout for connection");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_CONNECTING: {
                     if (connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         connection->data_write_flag == CL_COM_DATA_READY) {
                        return_value = connection->complete_request(*handle->connection_list, connection_list_lock,
                                                                    handle->open_connection_timeout, CL_W_SELECT);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_READ &&
                               return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              DPRINTF_LAYER(COMMD_LAYER, "connection establish error: %s",
                                            ocs::comm::error_text(return_value));
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           } else if (cl_com_get_ignore_timeouts_flag()) {
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (connection->connection_state == CL_CONNECTED) {
                           cl_commlib_finish_request_completeness(connection);
                           /* connection is now in connect state, do select before next reading */
                           connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }
                     } else {
                        /* check timeouts */
                        if (connection->read_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->read_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              DPRINTF_LAYER(COMMD_LAYER, "read timeout for connection completion");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                        if (connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->write_buffer_timeout_time ||
                               cl_com_get_ignore_timeouts_flag()) {
                              DPRINTF_LAYER(COMMD_LAYER, "write timeout for connection completion");
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }

                  case CL_CONNECTED: {
                     if (connection->fd_ready_for_write == CL_COM_DATA_READY &&
                         connection->data_write_flag == CL_COM_DATA_READY &&
                         connection->connection_sub_state != CL_COM_DONE) {
                        return_value = cl_commlib_handle_connection_write(connection);
                        if (return_value != CL_RETVAL_OK) {
                           if (return_value != CL_RETVAL_UNCOMPLETE_WRITE &&
                               return_value != CL_RETVAL_SELECT_ERROR) {
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                              DPRINTF_LAYER(COMMD_LAYER, "write to connection: setting close flag! Reason: %s",
                                            ocs::comm::error_text(return_value));
                              std::string error_text;
                              ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                       connection->remote->comp_host.c_str(),
                                                       connection->remote->comp_name.c_str(),
                                                       connection->remote->comp_id);
                              cl_commlib_push_application_error(CL_LOG_ERROR, return_value, error_text.c_str());
                           } else if (cl_com_get_ignore_timeouts_flag() &&
                                      !cl_com_close_handshake_pending(handle, connection)) {
                              // timeouts are ignored, but a partly written message does not
                              // close a connection whose close handshake is pending, see
                              // cl_com_close_handshake_pending(), it is closed after its close time
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     } else {
                        /* check timeouts */
                        if (connection->write_buffer_timeout_time != 0) {
                           if (now.tv_sec >= connection->write_buffer_timeout_time) {
                              DPRINTF_LAYER(COMMD_LAYER, "write timeout for connected endpoint");
                              std::string error_text;
                              ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                       connection->remote->comp_host.c_str(),
                                                       connection->remote->comp_name.c_str(),
                                                       connection->remote->comp_id);
                              cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SEND_TIMEOUT,
                                                                error_text.c_str());
                              connection->connection_state = CL_CLOSING;
                              connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                           }
                        }
                     }
                     break;
                  }
                  default: {
                     break;
                  }
               } /* end of switch */

               cl_com_handle_ccm_process(connection);

               if (connection->connection_sub_state == CL_COM_DONE) {
                  /* wake up read thread when a connection should be removed */
                  trigger_read_thread = 1;
               }
               if (connection->data_write_flag == CL_COM_DATA_READY) {
                  /* still data to write, do not wait for events */
                  wait_for_events = 0;
               }
            }

            /* now take list entry and add it at least if there are more connections */
            /* this must be done in order to NOT prefer the first connection in list */
            handle->connection_list->rotate(connection_list_lock);

            connection_list_lock.unlock();
            if (trigger_read_thread != 0) {
               cl_commlib_trigger_thread_event(handle->read_thread);
            }
            break;
         default:
            wait_for_events = 1;
            DPRINTF_LAYER(COMMD_LAYER, "got error: %s", ocs::comm::error_text(ret_val));
            break;
      }  /* switch */
      /* look for write_ready external file descriptors and call their callback functions */
      cl_com_trigger_external_fds(handle, CL_W_SELECT);

      if (wait_for_events != 0) {
         if ((ret_val = thread_config->wait_for_event(handle->select_sec_timeout,
                                                      handle->select_usec_timeout)) != CL_RETVAL_OK) {
            switch (ret_val) {
               case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
                  DPRINTF_LAYER(COMMD_LAYER, "WRITE THREAD GOT CONDITION WAIT TIMEOUT");
                  break;
               default:
                  DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", ocs::comm::error_text(ret_val));
                  do_exit = 1;
            }
         }
         /* set event count to zero, because this thread will
            not wait when something is to do */
         thread_config->clear_events();
      }
   }
   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");

   // a thread that ends without being cancelled frees its thread data here (CS-3468)
   cl_thread_read_write_thread_cleanup_function(thread_config);

   /* at least set exit state */
   thread_config->announce_exit();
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
   DENTER(COMMD_LAYER);
   std::string resolved_host;
   int ret_val;

   if (refresh_aliases != 0) {
      /* TODO: refresh host alias file? But it's never used */
      DPRINTF_LAYER(COMMD_LAYER, "getuniquehostname() refresh of alias file not implemented");
   }
   ret_val = ocs::comm::HostResolve::cached_by_name(hostin, &resolved_host, nullptr, nullptr, nullptr);
   if (!resolved_host.empty()) {
      if (resolved_host.size() >= CL_MAXHOSTNAMELEN) {
         std::string error_text;
         ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_HOSTNAME_EXEEDS_MAX_HOSTNAME_LENGTH_SU,
                                  resolved_host.c_str(), static_cast<uint32_t>(CL_MAXHOSTNAMELEN - 1));
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_HOSTNAME_LENGTH_ERROR, error_text.c_str());
         DRETURN(CL_RETVAL_HOSTNAME_LENGTH_ERROR);
      }
      snprintf(hostout, CL_MAXHOSTNAMELEN, "%s", resolved_host.c_str());
   }
   DRETURN(ret_val);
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
         DPRINTF_LAYER(COMMD_LAYER, "skipping application message queue update - time not reached");
         return;
      }
      handle->last_message_queue_cleanup_time.tv_sec = now.tv_sec;
      handle->last_message_queue_cleanup_time.tv_usec = now.tv_usec;

      DPRINTF_LAYER(COMMD_LAYER, "checking application message queue for out-timed messages ...");

      // lock order: messages ready mutex, received message queue, received message list (see @ref commlib_lock_order)
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
      if (handle->messages_ready_for_read != 0) {
         struct timeval now;
         long timeout_time = 0;
         ocs::comm::Connection *connection = nullptr;

         /* compute timeout */
         gettimeofday(&now, nullptr);

         const ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
         // a copy: entries are removed on the way, also ones of a connection that comes again later; a connection
         // seen twice has no timed out message left the second time
         for (ocs::comm::Connection *queued : handle->received_message_queue->snapshot(received_queue_lock)) {
            connection = queued;

            const ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
            const ocs::comm::MessageList::Messages &received =
               connection->received_message_list->messages(received_list_lock);
            // the iterator moves on before its message is removed; removing a message leaves the others in place
            for (auto it = received.begin(); it != received.end();) {
               cl_com_message_t *message = *it;
               ++it;
               if (message != nullptr && message->message_state == CL_MS_READY) {
                  timeout_time = message->message_receive_time.tv_sec + handle->message_timeout;
                  if (timeout_time <= now.tv_sec) {
                     DPRINTF_LAYER(COMMD_LAYER, "removing message because of message_timeout");

                     cl_message_list_remove_receive(connection, received_list_lock, message);
                     handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                     handle->received_message_queue->remove_first(received_queue_lock, connection);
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
 * Counted are the messages in the handle's send message queue, which an external thread fills
 * and the write thread moves to the connection, and the messages in the send message list of the
 * connection, which stay there until they are completely written (CS-3816).
 *
 * The connection list is locked by a scoped guard while the send message list of its first connection counts
 * its messages under its own lock.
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
   DENTER(COMMD_LAYER);
   unsigned long elems = 0;

   if (handle != nullptr) {
      // the queue first: the write thread takes a message off the queue and appends it to the
      // connection under the queue lock, so a message is always seen in one of them
      if (handle->send_message_queue != nullptr) {
         const ocs::comm::SendMessageQueue::Lock send_queue_lock =
            handle->send_message_queue->lock();
         elems = handle->send_message_queue->size(send_queue_lock);
      }
      if (handle->connection_list != nullptr) {
         ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
         const ocs::comm::ConnectionList::Connections &connections =
            handle->connection_list->connections(connection_list_lock);
         if (!connections.empty()) {
            elems += connections.front()->send_message_list->size();
         }
      }
   }
   DRETURN(elems);
}

