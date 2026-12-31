#pragma once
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
 *
 * What an application calls. The lifecycle is:
 *
 * 1. #cl_com_setup_commlib once per process, choosing whether the commlib
 *    runs threads of its own (#cl_thread_mode_t);
 * 2. #cl_com_create_handle per participant - the qmaster creates a service
 *    handle, a client a non-service one;
 * 3. #cl_commlib_send_message and #cl_commlib_receive_message;
 * 4. #cl_commlib_shutdown_handle, then #cl_com_cleanup_commlib.
 *
 * In #CL_NO_THREAD mode the application additionally has to call
 * #cl_commlib_trigger from its main loop, or nothing moves.
 *
 * Almost everything here returns a `CL_RETVAL_*` code from
 * `comm/lists/ocs_Errors.h`; #ocs::comm::error_text turns one into a sentence.
 *
 * @see @ref cl_data_types.h for the handle, connection and message types
 */

/** @page commlib_lock_order Commlib lock order
 *
 * A thread that holds more than one of the following locks must have taken them in this order, outermost
 * first, and releases them in reverse. Any subset may be taken, but never one that comes earlier in the list
 * while one that comes later is held:
 *
 * 1. `cl_com_handle_list_mutex`, then the lock of the handle list itself
 * 2. `handle->send_message_queue`
 * 3. `handle->connection_list_mutex`
 * 4. `handle->connection_list`
 * 5. `handle->messages_ready_mutex`
 * 6. `handle->received_message_queue`
 * 7. `connection->received_message_list`
 * 8. `connection->send_message_list`
 *
 * The send message queue comes before the connection list because flushing it appends the messages to the
 * connections, opening a connection where needed. The messages ready mutex and the received message queue come
 * before the received message list of a connection because #cl_commlib_receive_message and the timeout sweep of
 * the commlib's own thread walk the queue and lock the list of each queued connection without holding the
 * connection list (CS-3425). The send message list is innermost: an acknowledge is queued while the received
 * message list is held.
 *
 * The host list (with its alias list inside), the endpoint list, the parameter list, the setup state
 * (cl_com_setup_mutex) and the application error list may be taken while any of the locks above is held, but never
 * take one of them.
 */

#include <cinttypes>
#include <memory>
#include <string>
#include <vector>

#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ApplicationTypes.h"
#include "comm/cl_data_types.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_HostResolve.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"
#include "comm/ocs_EndpointList.h"
#include "comm/ocs_SslSetup.h"
#include "comm/ocs_StatusMessage.h"

/** @brief Component name a `qping -dump` client connects under
 *
 * The commlib recognises a peer by this name and starts feeding it the debug
 * stream instead of treating it as an ordinary client.
 */
#define CL_COM_DEBUG_CLIENT_NAME "debug_client"

/* commlib init and hostlist functions */
std::shared_ptr<ocs::comm::HostList> cl_com_get_host_list();

ocs::comm::EndpointList *cl_com_get_endpoint_list();

int cl_com_set_parameter_list_value(const char *parameter, const char *value);

int cl_com_get_parameter_list_value(const char *parameter, std::string *value);

int cl_com_get_parameter_list_string(std::string *param_string);

int cl_com_remove_parameter_list_value(const char *parameter);

int cl_com_update_parameter_list(const char *parameter);

/* application log functions */
int cl_commlib_push_application_error(cl_log_t cl_err_type, int cl_error, const char *cl_info);

int cl_com_setup_commlib(cl_thread_mode_t t_mode);

void ocs_comm_enable_debug_messages();

bool cl_com_setup_commlib_complete();

int cl_com_cleanup_commlib();


/* local handle functions */
cl_com_handle_t *cl_com_create_handle(int *commlib_error,
                                      cl_framework_t framework,
                                      cl_xml_connection_type_t data_flow_type,
                                      bool service_provider,
                                      int port,
                                      cl_tcp_connect_t tcp_connect_mode,
                                      const char *component_name,
                                      unsigned long component_id,
                                      int select_sec_timeout,
                                      int select_usec_timeout);

int cl_commlib_shutdown_handle(cl_com_handle_t *handle, bool return_for_messages);

cl_com_handle_t *cl_com_get_handle(const char *component_name,
                                   unsigned long component_id);  /* CR check */

#if defined(OCS_WITH_OPENSSL)
bool cl_commlib_handle_ssl_client_context_refreshed(cl_com_handle_t *handle);
int cl_commlib_handle_update_ssl_client_context(cl_com_handle_t *handle);
int cl_commlib_check_refresh_server_context(cl_com_handle_t *handle, bool &was_renewed, std::string &error);
#endif

/* commlib parameter functions */
int cl_com_set_synchron_receive_timeout(cl_com_handle_t *handle, int timeout);
int cl_com_set_wait_for_ccrm_ignored_timeouts(cl_com_handle_t *handle, bool wait);
bool cl_com_close_handshake_pending(const cl_com_handle_t *handle,
                                    const ocs::comm::Connection *connection);

/* debug client functions */
int cl_com_create_debug_client_setup(cl_debug_client_setup_t **new_setup,
                                     cl_debug_client_t dc_mode,
                                     bool dc_dump_flag,
                                     int dc_app_log_level);

int cl_com_free_debug_client_setup(cl_debug_client_setup_t **new_setup);

int cl_connection_list_destroy_connections_to_close(cl_com_handle_t *handle);

int cl_com_set_handle_fds(cl_com_handle_t *handle, std::vector<int> *fds);

int cl_com_get_service_port(cl_com_handle_t *handle, int *port);

int cl_com_get_connect_port(cl_com_handle_t *handle, int *port);


int cl_com_set_alias_file(const char *alias_file);

int cl_com_set_host_list_times(unsigned long entry_life_time, unsigned long entry_update_time,
                               unsigned long entry_reresolve_time);

int cl_com_append_host_alias(char *local_resolved_name, char *alias_name);

int cl_com_remove_host_alias(char *alias_name);

int cl_com_specify_ssl_configuration(const ocs::comm::SslSetup *new_config);
int cl_com_update_ssl_configuration(const ocs::comm::SslSetup *new_config);

void cl_com_ignore_timeouts(bool flag);

bool cl_com_get_ignore_timeouts_flag();

int cl_com_append_known_endpoint_from_name(const char *unresolved_comp_host, const char *comp_name,
                                           unsigned long comp_id,
                                           int service_port, cl_xml_connection_autoclose_t autoclose, bool is_static);

int
cl_com_remove_known_endpoint_from_name(const char *unresolved_comp_host, const char *comp_name, unsigned long comp_id);

int cl_com_get_known_endpoint_port_from_name(const char *unresolved_comp_host, const char *comp_name,
                                             unsigned long comp_id, int *service_port);

int cl_com_get_known_endpoint_autoclose_mode_from_name(const char *unresolved_comp_host, const char *comp_name,
                                                       unsigned long comp_id,
                                                       cl_xml_connection_autoclose_t *auto_close_mode);

int cl_com_append_known_endpoint(cl_com_endpoint_t *endpoint, int service_port, cl_xml_connection_autoclose_t autoclose,
                                 bool is_static);

int cl_com_remove_known_endpoint(cl_com_endpoint_t *endpoint);

int cl_com_get_known_endpoint_port(cl_com_endpoint_t *endpoint, int *service_port);

int
cl_com_get_known_endpoint_autoclose_mode(cl_com_endpoint_t *endpoint, cl_xml_connection_autoclose_t *auto_close_mode);


int cl_com_set_max_connections(cl_com_handle_t *handle, unsigned long value);

int cl_com_get_max_connections(cl_com_handle_t *handle, unsigned long *value);

int cl_com_set_auto_close_mode(cl_com_handle_t *handle, cl_xml_connection_autoclose_t mode);

int cl_com_get_auto_close_mode(cl_com_handle_t *handle, cl_xml_connection_autoclose_t *mode);

int cl_com_set_max_connection_close_mode(cl_com_handle_t *handle, cl_max_count_t mode);

int cl_com_get_actual_statistic_data(cl_com_handle_t *handle, cl_com_handle_statistic_t **statistics);

int cl_com_free_handle_statistic(cl_com_handle_statistic_t **statistic);

/* commlib external file descriptor functions */
int cl_com_external_fd_register(cl_com_handle_t *handle, int fd, cl_fd_func_t callback, cl_select_method_t mode,
                                void *user_data);

int cl_com_external_fd_unregister(cl_com_handle_t *handle, int fd);

int cl_com_external_fd_set_write_ready(cl_com_handle_t *handle, int fd);

/* application can set application status for SIRM messages */
int cl_com_set_status_func(cl_app_status_func_t status_func);

/* application can refuse connecting endpoints, e.g. while it is still starting up */
int cl_com_set_admission_func(cl_app_admission_func_t admission_func);

cl_app_admission_func_t cl_com_get_admission_func();

/* whether the service refused exactly this connection of the handle as "service not ready", and why */
bool cl_com_connection_refused_not_ready(const cl_com_handle_t *handle, uint64_t connection_serial,
                                         std::string *reason);

/* application can set an error function */
int cl_com_set_error_func(cl_error_func_t error_func);

int cl_com_set_tag_name_func(cl_tag_name_func_t tag_name_func);

int cl_com_setup_callback_functions(ocs::comm::Connection *connection);

/* allow application to send messages to connected debug clients */
int cl_com_application_debug(cl_com_handle_t *handle, const char *message);


const std::string &cl_com_get_resolvable_hosts();

const std::string &cl_com_get_unresolvable_hosts();

unsigned long cl_com_messages_in_send_queue(cl_com_handle_t *handle);

bool cl_com_is_valid_fd(int fd);

cl_thread_mode_t cl_commlib_get_thread_state();

int cl_com_setup_connection(cl_com_handle_t *handle,
                            ocs::comm::Connection **connection);

/** @name The calls an application actually makes
 *
 * Everything above is setup and configuration; these five are the working
 * interface.
 *
 * @todo The names are inconsistent - `cl_com_*` and `cl_commlib_*` are used
 *       for both configuration and operations, with no rule behind which is
 *       which.
 * @{
 */

int cl_commlib_trigger(cl_com_handle_t *handle, int synchron);


int cl_commlib_close_connection(cl_com_handle_t *handle,
                                const char *un_resolved_hostname,
                                const char *component_name,
                                unsigned long component_id,
                                bool return_for_messages);

int cl_commlib_open_connection(cl_com_handle_t *handle,
                               const char *un_resolved_hostname, const char *component_name, unsigned long component_id);


int cl_commlib_receive_message(cl_com_handle_t *handle,
                               char *un_resolved_hostname, char *component_name, unsigned long component_id,
                               bool synchron,
                               unsigned long response_mid,
                               cl_com_message_t **message,
                               cl_com_endpoint_t **sender);

#if defined(ENABLE_DEBUG_CHECKS)
/** @brief Where cl_commlib_receive_message() calls its test hook (debug builds only, CS-3439) */
enum class ocs_commlib_receive_hook_point {
   released,   ///< the message is taken out, the messages ready mutex is released, the connection list is not locked
   checked     ///< the validity check under the connection list is done and the list is released again
};

/** @brief Test hook of cl_commlib_receive_message() (debug builds only, CS-3439)
 *
 * Called by the receiving thread without any commlib lock held. At `released` the connection may already be freed
 * and must not be dereferenced; the hook may block to let another thread close or replace it.
 *
 * @param point where the hook is called
 * @param connection the connection the message came in on; compare only, never dereference
 * @param valid at `checked`: whether the connection was still the one the message came in on, so the acknowledge
 *              and the close processing ran; false at `released`
 */
using ocs_commlib_receive_hook_t = void (*)(ocs_commlib_receive_hook_point point,
                                            const ocs::comm::Connection *connection, bool valid);

void ocs_commlib_set_receive_hook(ocs_commlib_receive_hook_t hook);
#endif

int cl_commlib_send_message(cl_com_handle_t *handle,
                            const char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                            cl_xml_ack_type_t ack_type,
                            ocs::ByteBuffer &&payload,
                            unsigned long *mid,
                            unsigned long response_mid,
                            unsigned long tag,
                            bool wait_for_ack,
                            uint64_t *connection_serial = nullptr,
                            bool *queued = nullptr);

int cl_commlib_check_for_ack(cl_com_handle_t *handle,
                             const char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                             unsigned long mid,
                             bool do_block);

int cl_commlib_get_endpoint_status(cl_com_handle_t *handle,
                                   char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                                   std::unique_ptr<ocs::comm::StatusInfo> &status,
                                   uint64_t *connection_serial = nullptr);

int cl_commlib_search_endpoint(cl_com_handle_t *handle,
                               const char *un_resolved_hostname, const char *component_name, unsigned long component_id,
                               bool only_connected,
                               std::vector<ocs::comm::EndpointEntry> &matches);


int cl_commlib_get_connect_time(cl_com_handle_t *handle, const char *un_resolved_hostname, const char *component_name,
                                unsigned long component_id, unsigned long *msg_time);

/** @brief Placeholder from the pre-commlib API
 *
 * @warning A dummy. Accepted where the old interface expected a timeout
 *          parameter and ignored everywhere.
 */
#define HEARD_FROM_TIMEOUT 1

int cl_commlib_set_connection_param(cl_com_handle_t *handle, int parameter, int value);

bool cl_commlib_get_global_param(cl_global_settings_params_t parameter);

int cl_commlib_set_global_param(cl_global_settings_params_t parameter, bool value);

int cl_commlib_set_address_from_hostname(const char *format);

const char *cl_commlib_get_address_from_hostname();

int
cl_commlib_get_last_message_time(cl_com_handle_t *handle, const char *un_resolved_hostname, const char *component_name,
                                 unsigned long component_id, unsigned long *msg_time);
/** @} */


/** @name Compatibility with the old `commd` error names
 *
 * Kept so that code written against the predecessor library still compiles.
 * @{
 */
#define COMMD_NACK_UNKNOWN_HOST CL_RETVAL_UNKNOWN_HOST_ERROR   ///< @todo Verify this mapping is still the right one
#define COMMD_NACK_CONFLICT CL_RETVAL_ENDPOINT_NOT_UNIQUE      ///< An endpoint of that name and id already exists
#define CL_FIRST_FREE_EC    32                                 ///< Lowest event client id an application may use
/** @} */

int getuniquehostname(const char *hostin, char *hostout, int refresh_aliases);
