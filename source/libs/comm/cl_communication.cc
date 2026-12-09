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
 * @brief The protocol layer under the public interface
 */

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <climits>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/poll.h>
#include <sys/time.h>

#include "uti/ocs_parse_number.h"
#include "uti/sge_hostname.h"
#include "uti/sge_io.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_Tokenizer.h"

#include "comm/lists/cl_util.h"
#include "comm/cl_commlib.h"
#include "comm/cl_data_types.h"
#include "comm/cl_tcp_framework.h"
#include "comm/ocs_HostList.h"
#include "comm/ocs_AppMessageQueue.h"
#include "comm/cl_communication.h"
#include "comm/ocs_MessageList.h"
#include "comm/msg_commlib.h"

/** @def CL_DO_COMMUNICATION_DEBUG
 * @brief Log every state transition of every connection
 *
 * Off by default; what it produces is only readable when chasing one
 * connection that will not complete its handshake.
 */
#define CL_DO_COMMUNICATION_DEBUG 0

#if CL_DO_COMMUNICATION_DEBUG
static void  cl_dump_connection(cl_com_connection_t* connection);
static void cl_dump_private(cl_com_connection_t* connection);
#endif

static int cl_com_gethostbyname(const char *hostname, cl_com_hostent_t **hostent, int *system_error);

static int cl_com_gethostbyaddr(struct in_addr *addr, cl_com_hostent_t **hostent, int *system_error_retval);

static int cl_com_dup_host(char **host_dest, const char *source, cl_host_resolve_method_t method, const char *domain);

static bool cl_ingore_timeout = false;

static bool cl_com_is_ip_address_string(const char *hostname, struct in_addr *addr);


/** @brief Are these the same endpoint?
 * @param endpoint1 one endpoint
 * @param endpoint2 the other
 * @return 1 when component name, id and host all match, else 0
 */
int cl_com_compare_endpoints(cl_com_endpoint_t *endpoint1, cl_com_endpoint_t *endpoint2) {  /* CR check */
   if (endpoint1 != nullptr && endpoint2 != nullptr) {
      if (endpoint1->comp_id == endpoint2->comp_id) {
         if (endpoint1->comp_host && endpoint1->comp_name &&
             endpoint2->comp_host && endpoint2->comp_name) {
            if (strcmp(endpoint1->comp_name, endpoint2->comp_name) == 0) {
               if (cl_com_compare_hosts(endpoint1->comp_host, endpoint2->comp_host) == CL_RETVAL_OK) {
                  return 1;
               }
            }
         }
      }
   }
   return 0;
}

#if CL_DO_COMMUNICATION_DEBUG
void cl_com_dump_endpoint(cl_com_endpoint_t* endpoint, const char* text) {
   if (endpoint == nullptr) {
      CL_LOG(CL_LOG_DEBUG,"endpoint is nullptr");
      return;
   }
   if (endpoint->comp_host == nullptr || endpoint->comp_name == nullptr ) {
      CL_LOG(CL_LOG_DEBUG,"endpoint data is nullptr");
      return;
   }
   if (text != nullptr) {
      CL_LOG_STR_STR_INT(CL_LOG_DEBUG, text, endpoint->comp_host, endpoint->comp_name, (int)endpoint->comp_id );
   } else {
      CL_LOG_STR_STR_INT(CL_LOG_DEBUG, "", endpoint->comp_host, endpoint->comp_name, (int)endpoint->comp_id );
   }
}
#endif

/** @brief Release a message and its payload
 *
 * The payload goes with the message unless it was moved out before.
 *
 * @param message the message, made with cl_com_create_message(); set to nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if there is no message
 */
int cl_com_free_message(cl_com_message_t **message) {   /* CR check */
   if (message == nullptr || *message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((*message)->message_sirm != nullptr) {
      CL_LOG(CL_LOG_WARNING, "freeing sirm in message struct");
      cl_com_free_sirm_message(&((*message)->message_sirm));
   }
   ocs::uti::destroy(*message);
   return CL_RETVAL_OK;
}

/** @def CL_DEBUG_MESSAGE_FORMAT_STRING
 * @brief Line format of a message in the debug client stream
 *
 * Sixteen tab separated fields. `qping -dump` parses this, so the field order
 * is part of that tool's interface and cannot be rearranged freely.
 *
 * @note Defined inside a function body, so the block has to sit at file scope
 *       - doxygen lists it as a file macro and takes no comment beside it.
 */

/* WARNING: connection_list must be locked by caller */
/** @brief Queue one line for the attached debug clients
 * @param connection the connection the line is about
 * @param message the text, may be nullptr when `ms` carries it
 * @param ms the message being reported, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_add_debug_message(cl_com_connection_t *connection, const char *message, cl_com_message_t *ms) {
#define CL_DEBUG_MESSAGE_FORMAT_STRING "%lu\t%.6f\t%s\t%s\t%s\t%s\t%s\t%s\t%lu\t%lu\t%lu\t%s\t%s\t%s\t%s\t%lu\n"

   cl_com_handle_t *handle = nullptr;
   int ret_val = CL_RETVAL_OK;
   struct timeval now;
   char *dm_buffer = nullptr;
   unsigned long dm_buffer_len = 0;
   char *xml_msg_buffer = nullptr;
   cl_com_debug_message_tag_t debug_message_tag = CL_DMT_MESSAGE;

   char sender[256];
   char receiver[256];
   char message_time[256];
   char commlib_time[256];
   char message_tag_number[256];

   const char *message_tag = nullptr;
   const char *xml_data = "n.a.";
   const char *snd_host = "?";
   const char *snd_comp = "?";
   unsigned long snd_id = 0;
   const char *rcv_host = "?";
   const char *rcv_comp = "?";
   unsigned long rcv_id = 0;
   bool outgoing = false;
   const char *direction = "<-";
   unsigned long nr_of_connections = 0;

   double time_now = 0.0;
   double msg_time = 0.0;
   double com_time = 0.0;
   const char *info = nullptr;

   if (connection == nullptr || ms == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   handle = connection->handler;
   if (handle == nullptr) {
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   /* don't add default case for this switch! */
   switch (handle->debug_client_setup->dc_mode) {
      case CL_DEBUG_CLIENT_OFF:
      case CL_DEBUG_CLIENT_APP:
         return CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED;
      case CL_DEBUG_CLIENT_MSG:
      case CL_DEBUG_CLIENT_ALL:
         break;
   }

   if (handle->debug_client_setup->dc_debug_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (handle->connection_list != nullptr) {
      nr_of_connections = handle->connection_list->size();
   }

   if (message == nullptr) {
      info = "n.a.";
   } else {
      info = (char *) message;
   }

   gettimeofday(&now, nullptr);
   time_now = now.tv_sec + (now.tv_usec / 1000000.0);
   if (ms->message_send_time.tv_sec != 0) {
      outgoing = true;
      /* set message_time to message creation time */
      msg_time = ms->message_insert_time.tv_sec + (ms->message_insert_time.tv_usec / 1000000.0);
      snprintf(message_time, 256, "%.6f", msg_time);

      /* set commlib_time to commlib linger time */
      msg_time = ms->message_send_time.tv_sec + (ms->message_send_time.tv_usec / 1000000.0);
      com_time = msg_time - (ms->message_insert_time.tv_sec + (ms->message_insert_time.tv_usec / 1000000.0));
      snprintf(commlib_time, 256, "%.6f", com_time);

   } else {
      msg_time = ms->message_receive_time.tv_sec + (ms->message_receive_time.tv_usec / 1000000.0);
      snprintf(message_time, 256, "%.6f", msg_time);

      if (ms->message_remove_time.tv_sec != 0) {
         com_time = (ms->message_remove_time.tv_sec + (ms->message_remove_time.tv_usec / 1000000.0)) - msg_time;
         snprintf(commlib_time, 256, "%.6f", com_time);
      } else {
         snprintf(commlib_time, 256, "%.6s", "-.-");
      }
   }
   if (outgoing) {
      direction = "->";
   }
   if (connection->local != nullptr) {
      if (connection->local->comp_host != nullptr) {
         snd_host = connection->local->comp_host;
      }
      if (connection->local->comp_name != nullptr) {
         snd_comp = connection->local->comp_name;
      }
      snd_id = connection->local->comp_id;
   }
   if (connection->remote != nullptr) {
      if (connection->remote->comp_host != nullptr) {
         rcv_host = connection->remote->comp_host;
      }
      if (connection->remote->comp_name != nullptr) {
         rcv_comp = connection->remote->comp_name;
      }
      rcv_id = connection->remote->comp_id;
   }


   snprintf(sender, 256, "%s/%s/%lu", snd_host, snd_comp, snd_id);
   snprintf(receiver, 256, "%s/%s/%lu", rcv_host, rcv_comp, rcv_id);


   if (connection->tag_name_func != nullptr && ms->message_tag != 0) {
      message_tag = connection->tag_name_func(ms->message_tag);
   } else {
      CL_LOG(CL_LOG_INFO, "no message tag function set");
   }

   if (handle->debug_client_setup->dc_dump_flag) {
      switch (ms->message_df) {
         case CL_MIH_DF_UNDEFINED:
            break;

         case CL_MIH_DF_BIN: {
            cl_util_get_ascii_hex_buffer(reinterpret_cast<unsigned char *>(ms->payload.data()), ms->payload.size(),
                                         &xml_msg_buffer, nullptr);
            if (xml_msg_buffer != nullptr) {
               xml_data = xml_msg_buffer;
            }
         }
            break;
         default: {
            xml_msg_buffer = sge_malloc((ms->payload.size() + 1) * sizeof(char));
            if (xml_msg_buffer != nullptr) {
               if (!ms->payload.empty()) {
                  memcpy(xml_msg_buffer, ms->payload.data(), ms->payload.size());
               }
               xml_msg_buffer[ms->payload.size()] = 0;
               xml_data = xml_msg_buffer;
            }
         }
      }
   }

   if (message_tag == nullptr) {
      snprintf(message_tag_number, 256, "%lu", ms->message_tag);
      message_tag = message_tag_number;
   }

   dm_buffer_len += cl_util_get_ulong_number_length((unsigned long) debug_message_tag);
   dm_buffer_len += cl_util_get_double_number_length(time_now);
   dm_buffer_len += strlen(sender);
   dm_buffer_len += strlen(direction);
   dm_buffer_len += strlen(receiver);
   dm_buffer_len += strlen(cl_com_get_mih_df_string(ms->message_df));
   dm_buffer_len += strlen(cl_com_get_mih_mat_string(ms->message_mat));
   dm_buffer_len += strlen(message_tag);
   dm_buffer_len += cl_util_get_ulong_number_length(ms->message_id);
   dm_buffer_len += cl_util_get_ulong_number_length(ms->message_response_id);
   dm_buffer_len += cl_util_get_ulong_number_length(ms->message_length);
   dm_buffer_len += strlen(message_time);
   dm_buffer_len += strlen(xml_data);
   dm_buffer_len += strlen(info);
   dm_buffer_len += strlen(commlib_time);
   dm_buffer_len += cl_util_get_ulong_number_length(nr_of_connections);
   dm_buffer_len += strlen(CL_DEBUG_MESSAGE_FORMAT_STRING);
   dm_buffer_len += 1;

   dm_buffer = sge_malloc(sizeof(char) * dm_buffer_len);   // terminates on out of memory (CS-3105)
   snprintf(dm_buffer, dm_buffer_len, CL_DEBUG_MESSAGE_FORMAT_STRING,
            (unsigned long) debug_message_tag,
            time_now,
            sender,
            direction,
            receiver,
            cl_com_get_mih_df_string(ms->message_df),
            cl_com_get_mih_mat_string(ms->message_mat),
            message_tag,
            ms->message_id,
            ms->message_response_id,
            ms->message_length,
            message_time,
            xml_data,
            info,
            commlib_time,
            nr_of_connections);

   // the list was checked above
   handle->debug_client_setup->dc_debug_list->append(dm_buffer);

   sge_free(&dm_buffer);
   if (xml_msg_buffer != nullptr) {
      sge_free(&xml_msg_buffer);
   }

   return ret_val;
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
   // terminates on out of memory (CS-3105)
   tmp_setup = (cl_debug_client_setup_t *) sge_malloc(sizeof(cl_debug_client_setup_t));

   tmp_setup->dc_debug_list = new ocs::comm::StringList();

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

   delete (*dc_setup)->dc_debug_list;
   (*dc_setup)->dc_debug_list = nullptr;
   sge_free(dc_setup);
   return CL_RETVAL_OK;
}


#if defined(OCS_WITH_OPENSSL)
/** @brief Build an SSL configuration for the TLS framework
 *
 * @param new_setup receives the configuration
 * @param ssl_cert_mode whether the file parameters are names or PEM data
 * @param ssl_method which method is handed to `SSL_CTX_new()`
 * @param ssl_client_cert_file certificate used to verify the peer, may be empty
 * @param ssl_server_cert_file certificate identifying us
 * @param ssl_server_key_file key identifying us
 * @param allow_incomplete accept a configuration that is missing files
 * @param needs_client_cert fail when the client certificate cannot be read;
 *        the qmaster passes false, because `act_qmaster` can name a host for
 *        which no certificate exists
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_create_ssl_setup(cl_ssl_setup_t **new_setup,
                            cl_ssl_cert_mode_t ssl_cert_mode,
                            cl_ssl_method_t ssl_method,
                            const char *ssl_client_cert_file,
                            const char *ssl_server_cert_file,
                            const char *ssl_server_key_file,
                            bool allow_incomplete, bool needs_client_cert) {
   cl_ssl_setup_t *tmp_setup = nullptr;

   if (new_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (*new_setup != nullptr) {
      CL_LOG(CL_LOG_ERROR, "setup configuration pointer is not nullptr");
      return CL_RETVAL_PARAMS;
   }

   switch (ssl_method) {
      case CL_SSL_TLS:
         break;
      default:
         CL_LOG(CL_LOG_ERROR, "unsupported ssl method");
         return CL_RETVAL_PARAMS;
   }


   tmp_setup = (cl_ssl_setup_t *) sge_malloc(sizeof(cl_ssl_setup_t));   // terminates on out of memory (CS-3105)

   memset(tmp_setup, 0, sizeof(cl_ssl_setup_t));

   tmp_setup->ssl_cert_mode = ssl_cert_mode;
   tmp_setup->ssl_method = ssl_method;

   if (ssl_client_cert_file != nullptr) {
      tmp_setup->ssl_client_cert_file = strdup(ssl_client_cert_file);
      if (tmp_setup->ssl_client_cert_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "client certificate file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }

   if (ssl_server_cert_file != nullptr) {
      tmp_setup->ssl_server_cert_file = strdup(ssl_server_cert_file);
      if (tmp_setup->ssl_server_cert_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else if (!allow_incomplete) {
      CL_LOG(CL_LOG_ERROR, "server certificate file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }

   if (ssl_server_key_file != nullptr) {
      tmp_setup->ssl_server_key_file = strdup(ssl_server_key_file);
      if (tmp_setup->ssl_server_key_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else if (!allow_incomplete) {
      CL_LOG(CL_LOG_ERROR, "server key file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }

   tmp_setup->needs_client_cert = needs_client_cert;
   *new_setup = tmp_setup;

   return CL_RETVAL_OK;
}
#endif

/** @brief Copy an SSL configuration
 * @param new_setup receives the copy
 * @param source the original
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_dup_ssl_setup(cl_ssl_setup_t **new_setup, cl_ssl_setup_t *source) {

   if (source == nullptr) {
      return CL_RETVAL_PARAMS;
   }

#if defined(OCS_WITH_OPENSSL)
   return cl_com_create_ssl_setup(new_setup,
                                  source->ssl_cert_mode,
                                  source->ssl_method,
                                  source->ssl_client_cert_file,
                                  source->ssl_server_cert_file,
                                  source->ssl_server_key_file,
                                  false, source->needs_client_cert);
#endif
      return CL_RETVAL_SSL_NOT_SUPPORTED;
}

/** @brief Release an SSL configuration
 * @param del_setup the configuration, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_ssl_setup(cl_ssl_setup_t **del_setup) {
   if (del_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (*del_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }


#if defined(OCS_WITH_OPENSSL)
   sge_free(&((*del_setup)->ssl_client_cert_file));
   sge_free(&((*del_setup)->ssl_server_cert_file));
   sge_free(&((*del_setup)->ssl_server_key_file));
#endif

   /* free structure itself */
   sge_free(del_setup);

   return CL_RETVAL_OK;
}

/** @brief Give a buffer a size that a peer chose, reporting out of memory instead of terminating
 *
 * Used where commlib allocates a size a peer announced: the payload of a received message (up to
 * CL_DEFINE_MAX_MESSAGE_LENGTH) and the copy of a connect message for the debug clients (CS-3262). A broken or
 * malicious peer must not end the daemon, so the `std::bad_alloc` of the allocation is caught here and becomes
 * #CL_RETVAL_MALLOC; the caller closes the connection. Every other allocation of commlib terminates the process on
 * out of memory - also the dump of a received payload for an attached `qping -dump` client
 * (cl_com_add_debug_message()), whose size follows the payload. The buffer is unchanged on an error.
 *
 * Debug builds have a test hook: while the fault point `comm_peer_sized_alloc` is armed, the allocation fails.
 *
 * @param buffer the buffer to resize
 * @param size the size the peer announced, in bytes
 * @return #CL_RETVAL_OK, or #CL_RETVAL_MALLOC if the memory cannot be had
 */
int
ocs_cl_com_resize_peer_sized(ocs::ByteBuffer &buffer, const std::size_t size) {
   try {
#if defined(ENABLE_DEBUG_CHECKS)
      if (ocs::uti::fault_point_is_armed("comm_peer_sized_alloc")) {
         throw std::bad_alloc();
      }
#endif
      buffer.resize(size);
   } catch (const std::bad_alloc &) {
      CL_LOG_INT(CL_LOG_ERROR, "cannot allocate the size announced by the peer, closing the connection:",
                 static_cast<int>(std::min<std::size_t>(size, INT_MAX)));
      return CL_RETVAL_MALLOC;
   }
   return CL_RETVAL_OK;
}

/** @brief Build a message and queue it on a connection
 * @param message receives the message; must point at nullptr
 * @param connection the connection
 * @param payload the payload, not empty; moved into the message on success, left untouched on an error
 * @param ack_type whether and when the peer acknowledges
 * @param response_id the message id this one answers, or 0
 * @param tag the application's own tag
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_setup_message(cl_com_message_t **message, cl_com_connection_t *connection, ocs::ByteBuffer &&payload,
                     const cl_xml_ack_type_t ack_type, const unsigned long response_id, const unsigned long tag) {

   int return_value = CL_RETVAL_OK;

   if (message == nullptr || *message != nullptr || connection == nullptr || payload.empty()) {
      return CL_RETVAL_PARAMS;
   }

   return_value = cl_com_create_message(message);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }
   (*message)->message_state = CL_MS_INIT_SND;
   (*message)->message_df = CL_MIH_DF_BIN;
   (*message)->message_mat = ack_type;
   (*message)->message_length = payload.size();
   (*message)->payload = std::move(payload);
   if (connection->last_send_message_id == 0) {
      /* the first send message will set last_send_message_id to 1 */
      /* last_send_message_id is initialized with 0 */
      connection->last_send_message_id = 1;
   }
   (*message)->message_id = connection->last_send_message_id;
   (*message)->message_tag = tag;
   (*message)->message_response_id = response_id;
   if (connection->last_send_message_id >= CL_DEFINE_MAX_MESSAGE_ID) {
      connection->last_send_message_id = 1;
   } else {
      connection->last_send_message_id = connection->last_send_message_id + 1;
   }
   switch (connection->connection_state) {
      case CL_CONNECTED:
      case CL_CLOSING:
         connection->data_write_flag = CL_COM_DATA_READY;
         break;
      case CL_DISCONNECTED:
      case CL_OPENING:
      case CL_ACCEPTING:
      case CL_CONNECTING:
         break;
   }
   return return_value;
}

/** @brief Allocate an empty message, without a payload
 *
 * Out of memory terminates the process, as sge_malloc() did (CS-3105).
 *
 * @param message receives it; must point at nullptr. Free it with cl_com_free_message()
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if @p message is nullptr or points at a message
 */
int cl_com_create_message(cl_com_message_t **message) {
   if (message == nullptr || *message != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // value-initialised: every field zero, the payload empty
   *message = ocs::uti::create<cl_com_message_t>();

   (*message)->message_state = CL_MS_UNDEFINED;
   (*message)->message_df = CL_MIH_DF_UNDEFINED;
   (*message)->message_mat = CL_MIH_MAT_UNDEFINED;
   return CL_RETVAL_OK;
}

/** @brief Allocate an empty connection
 * @param connection receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_create_connection(cl_com_connection_t **connection) {
   if (connection == nullptr || *connection != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // sge_malloc() terminates the process on out of memory (CS-3105), here and below
   *connection = (cl_com_connection_t *) sge_malloc(sizeof(cl_com_connection_t));

   /* init connection struct */
   (*connection)->check_endpoint_flag = false;
   (*connection)->is_read_selected = false;
   (*connection)->is_write_selected = false;
   (*connection)->check_endpoint_mid = 0;
   (*connection)->crm_state = CL_CRM_CS_UNDEFINED;
   (*connection)->crm_state_error = nullptr;
   (*connection)->error_func = nullptr;
   (*connection)->tag_name_func = nullptr;
   (*connection)->com_private = nullptr;
   (*connection)->data_buffer_size = CL_DEFINE_DATA_BUFFER_SIZE;
   (*connection)->auto_close_type = CL_CM_AC_UNDEFINED;
   (*connection)->read_buffer_timeout_time = 0;
   (*connection)->write_buffer_timeout_time = 0;
   (*connection)->data_write_buffer_pos = 0;
   (*connection)->data_write_buffer_processed = 0;
   (*connection)->data_write_buffer_to_send = 0;
   (*connection)->data_read_buffer_pos = 0;
   (*connection)->data_read_buffer_processed = 0;
   (*connection)->handler = nullptr;
   (*connection)->last_send_message_id = 0;
   (*connection)->last_received_message_id = 0;
   (*connection)->received_message_list = nullptr;
   (*connection)->send_message_list = nullptr;
   (*connection)->shutdown_timeout = 0;
   (*connection)->local = nullptr;
   (*connection)->remote = nullptr;
   (*connection)->client_dst = nullptr;
   (*connection)->service_handler_flag = CL_COM_SERVICE_UNDEFINED;
   (*connection)->framework_type = CL_CT_UNDEFINED;
   (*connection)->connection_type = CL_COM_UNDEFINED;
   (*connection)->data_write_flag = CL_COM_DATA_NOT_READY;
   (*connection)->data_read_flag = CL_COM_DATA_NOT_READY;
   (*connection)->fd_ready_for_write = CL_COM_DATA_NOT_READY;
   (*connection)->connection_state = CL_DISCONNECTED;
   (*connection)->connection_sub_state = CL_COM_SUB_STATE_UNDEFINED;
   (*connection)->data_flow_type = CL_CM_CT_UNDEFINED;
   (*connection)->was_accepted = false;
   (*connection)->was_opened = false;
   (*connection)->client_host_name = nullptr;
   (*connection)->data_format_type = CL_CM_DF_UNDEFINED;

   gettimeofday(&((*connection)->last_transfer_time), nullptr);
   memset(&((*connection)->connection_connect_time), 0, sizeof(struct timeval));
   memset(&((*connection)->connection_close_time), 0, sizeof(struct timeval));

   (*connection)->data_read_buffer = (cl_byte_t *) sge_malloc(sizeof(cl_byte_t) * ((*connection)->data_buffer_size));
   (*connection)->data_write_buffer = (cl_byte_t *) sge_malloc(sizeof(cl_byte_t) * ((*connection)->data_buffer_size));
   (*connection)->read_gmsh_header = (cl_com_GMSH_t *) sge_malloc(sizeof(cl_com_GMSH_t));
   (*connection)->statistic = (cl_com_con_statistic_t *) sge_malloc(sizeof(cl_com_con_statistic_t));

   (*connection)->read_gmsh_header->dl = 0;

   memset((*connection)->statistic, 0, sizeof(cl_com_con_statistic_t));
   gettimeofday(&((*connection)->statistic->last_update), nullptr);

   (*connection)->received_message_list = new ocs::comm::MessageList();

   (*connection)->send_message_list = new ocs::comm::MessageList();

   /* set application callback function pionters */
   cl_com_setup_callback_functions(*connection);

   return CL_RETVAL_OK;
}

#if CL_DO_COMMUNICATION_DEBUG
static void  cl_dump_connection(cl_com_connection_t* connection) {   /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_DEBUG, "connection is nullptr");
   } else {
      if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER ) {
         cl_com_dump_endpoint(connection->local,    "local:    ");
         cl_com_dump_endpoint(connection->remote,   "remote:   ");
      } else {
         CL_LOG(CL_LOG_DEBUG,"this is local service handler:");
         cl_com_dump_endpoint(connection->local, "local:    ");
      }
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_INT(CL_LOG_DEBUG,"elements in received_message_list:", (int)connection->received_message_list->size());
      CL_LOG_INT(CL_LOG_DEBUG,"elements in send_message_list:", (int)connection->send_message_list->size());
#endif
      if (connection->handler == nullptr) {
         CL_LOG(CL_LOG_DEBUG,"no handler pointer is set");
      } else {
         CL_LOG(CL_LOG_DEBUG,"handler pointer is set");
      }

      CL_LOG_STR(CL_LOG_DEBUG,"framework_type:",cl_com_get_framework_type(connection)  );
      CL_LOG_STR(CL_LOG_DEBUG,"connection_type:", cl_com_get_connection_type(connection) );
      CL_LOG_STR(CL_LOG_DEBUG,"service_handler_flag:", cl_com_get_service_handler_flag(connection) );
      CL_LOG_STR(CL_LOG_DEBUG,"data_write_flag:", cl_com_get_data_write_flag(connection) );
      CL_LOG_STR(CL_LOG_DEBUG,"data_read_flag:", cl_com_get_data_read_flag(connection) );
      CL_LOG_STR(CL_LOG_DEBUG,"connection_state:", cl_com_get_connection_state(connection) );
      CL_LOG_STR(CL_LOG_DEBUG,"data_flow_type:", cl_com_get_data_flow_type(connection) );

      if (connection->com_private == nullptr) {
         CL_LOG(CL_LOG_DEBUG,"com_private is not set");
      } else {
         cl_dump_private(connection);
      }
   }
}

static void cl_dump_private(cl_com_connection_t* connection) {  /* CR check */
   if (connection != nullptr) {
      switch(connection->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            cl_dump_tcp_private(connection);
            break;
         }
         case CL_CT_UNDEFINED: {
            break;
         }
      }
   } else {
      CL_LOG(CL_LOG_ERROR,"connection pointer is nullptr");
   }
}
#endif

/** @brief Read the length prefix that precedes every message
 *
 * The GMSH says how many bytes the following message has, so nothing else can
 * be read until this succeeded - which is why every read path starts here.
 *
 * @param connection the connection
 * @param only_one_read when set, do a single read call rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_read_GMSH(cl_com_connection_t *connection, unsigned long *only_one_read) {

   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return CL_RETVAL_PARAMS;
   }

   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_read_GMSH(connection, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Name of a connection's transport
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_framework_type(cl_com_connection_t *connection) {  /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
         return "CL_CT_TCP";
      case CL_CT_SSL_TLS:
         return "CL_CT_SSL_TLS";
      case CL_CT_UNDEFINED:
         return "CL_CT_UNDEFINED";
   }
   return "unexpected framework type";
}

/** @brief Name of a connection's direction
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_connection_type(cl_com_connection_t *connection) { /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->connection_type) {
      case CL_COM_RECEIVE: {
         return "CL_COM_RECEIVE";
      }
      case CL_COM_SEND: {
         return "CL_COM_SEND";
      }
      case CL_COM_SEND_RECEIVE: {
         return "CL_COM_SEND_RECEIVE";
      }
      case CL_COM_UNDEFINED: {
         return "CL_COM_UNDEFINED";
      }
   }
   CL_LOG(CL_LOG_WARNING, "undefined connection type");
   return "unknown";
}

/** @brief Whether a connection is the listening socket, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_service_handler_flag(cl_com_connection_t *connection) { /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->service_handler_flag) {
      case CL_COM_SERVICE_HANDLER: {
         return "CL_COM_SERVICE_HANDLER";
      }
      case CL_COM_CONNECTION: {
         return "CL_COM_CONNECTION";
      }
      case CL_COM_SERVICE_UNDEFINED: {
         return "CL_COM_SERVICE_UNDEFINED";
      }
      default: {
         CL_LOG(CL_LOG_ERROR, "undefined service handler flag type");
         return "unknown";
      }
   }
}

/** @brief Whether a connection has data to write, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_data_write_flag(cl_com_connection_t *connection) {  /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->data_write_flag) {
      case CL_COM_DATA_READY: {
         return "CL_COM_DATA_READY";
      }
      case CL_COM_DATA_NOT_READY: {
         return "CL_COM_DATA_NOT_READY";
      }
      default: {
         CL_LOG(CL_LOG_ERROR, "undefined data write flag type");
         return "unknown";
      }
   }
}

/** @brief Whether a connection has data to read, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_data_read_flag(cl_com_connection_t *connection) {  /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->data_read_flag) {
      case CL_COM_DATA_READY: {
         return "CL_COM_DATA_READY";
      }
      case CL_COM_DATA_NOT_READY: {
         return "CL_COM_DATA_NOT_READY";
      }
      default: {
         CL_LOG(CL_LOG_ERROR, "undefined data read flag type");
         return "unknown";
      }
   }
}

/** @brief Name of a connection's state
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_connection_state(cl_com_connection_t *connection) {   /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }

   switch (connection->connection_state) {
      case CL_DISCONNECTED: {
         return "CL_DISCONNECTED";
      }
      case CL_CLOSING: {
         return "CL_CLOSING";
      }
      case CL_OPENING: {
         return "CL_OPENING";
      }
      case CL_ACCEPTING: {
         return "CL_ACCEPTING";
      }
      case CL_CONNECTED: {
         return "CL_CONNECTED";
      }
      case CL_CONNECTING: {
         return "CL_CONNECTING";
      }
   }
   CL_LOG(CL_LOG_ERROR, "undefined marked to close flag type");
   return "unknown";
}

/** @brief Name of a connection's sub state
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_connection_sub_state(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }

   switch (connection->connection_state) {
      case CL_DISCONNECTED: {
         switch (connection->connection_sub_state) {
            case CL_COM_SUB_STATE_UNDEFINED:
               return "CL_COM_SUB_STATE_UNDEFINED";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_CLOSING: {
         switch (connection->connection_sub_state) {
            case CL_COM_DO_SHUTDOWN:
               return "CL_COM_DO_SHUTDOWN";
            case CL_COM_SHUTDOWN_DONE:
               return "CL_COM_SHUTDOWN_DONE";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_OPENING: {
         switch (connection->connection_sub_state) {
            case CL_COM_OPEN_INIT:
               return "CL_COM_OPEN_INIT";
            case CL_COM_OPEN_CONNECT:
               return "CL_COM_OPEN_CONNECT";
            case CL_COM_OPEN_CONNECTED:
               return "CL_COM_OPEN_CONNECTED";
            case CL_COM_OPEN_CONNECT_IN_PROGRESS:
               return "CL_COM_OPEN_CONNECT_IN_PROGRESS";
            case CL_COM_OPEN_SSL_CONNECT_INIT:
               return "CL_COM_OPEN_SSL_CONNECT_INIT";
            case CL_COM_OPEN_SSL_CONNECT:
               return "CL_COM_OPEN_SSL_CONNECT";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_CONNECTED: {
         switch (connection->connection_sub_state) {
            case CL_COM_WORK:
               return "CL_COM_WORK";
            case CL_COM_RECEIVED_CCM:
               return "CL_COM_RECEIVED_CCM";
            case CL_COM_SENDING_CCM:
               return "CL_COM_SENDING_CCM";
            case CL_COM_WAIT_FOR_CCRM:
               return "CL_COM_WAIT_FOR_CCRM";
            case CL_COM_SENDING_CCRM:
               return "CL_COM_SENDING_CCRM";
            case CL_COM_DONE:
               return "CL_COM_DONE";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }

      }
      case CL_CONNECTING: {
         switch (connection->connection_sub_state) {
            case CL_COM_READ_INIT:
               return "CL_COM_READ_INIT";
            case CL_COM_READ_GMSH:
               return "CL_COM_READ_GMSH";
            case CL_COM_READ_CM:
               return "CL_COM_READ_CM";
            case CL_COM_READ_INIT_CRM:
               return "CL_COM_READ_INIT_CRM";
            case CL_COM_READ_SEND_CRM:
               return "CL_COM_READ_SEND_CRM";
            case CL_COM_SEND_INIT:
               return "CL_COM_SEND_INIT";
            case CL_COM_SEND_CM:
               return "CL_COM_SEND_CM";
            case CL_COM_SEND_READ_GMSH:
               return "CL_COM_SEND_READ_GMSH";
            case CL_COM_SEND_READ_CRM:
               return "CL_COM_SEND_READ_CRM";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_ACCEPTING: {
         switch (connection->connection_sub_state) {
            case CL_COM_ACCEPT_INIT:
               return "CL_COM_ACCEPT_INIT";
            case CL_COM_ACCEPT:
               return "CL_COM_ACCEPT";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
   }
   CL_LOG(CL_LOG_ERROR, "undefined marked to close flag type");
   return "UNEXPECTED CONNECTION SUB STATE";
}

/** @brief Whether a connection is stream or message oriented, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_data_flow_type(cl_com_connection_t *connection) {  /* CR check */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return "nullptr";
   }
   switch (connection->data_flow_type) {
      case CL_CM_CT_STREAM: {
         return "CL_COM_STREAM";
      }
      case CL_CM_CT_MESSAGE: {
         return "CL_COM_MESSAGE";
      }
      default: {
         CL_LOG(CL_LOG_ERROR, "undefined data flow flag type");
         return "unknown";
      }
   }
}

/** @brief Make every pending operation give up at once
 *
 * Safe to call from a signal handler, which is the point: it is how a process
 * being shut down stops waiting on peers that will never answer.
 *
 * @param flag true to abort, false to resume normal timeout handling
 */
void cl_com_ignore_timeouts(bool flag) {
   /*
    * ATTENTION: This function must be signal handler save!!!
    * DO NOT call functions which call lock functions !!!
    */
   cl_ingore_timeout = flag;
}

/** @brief Is the abort flag set?
 * @return what #cl_com_ignore_timeouts was last given
 */
/** @brief Is the abort flag set?
 * @return what #cl_com_ignore_timeouts was last given
 */
bool cl_com_get_ignore_timeouts_flag() {
   if (cl_ingore_timeout) {
      CL_LOG(CL_LOG_WARNING, "ignoring all communication timeouts");
   }
   return cl_ingore_timeout;
}



/**
 * @brief Open a connection to a service handler
 *
 * This function is called to setup a connection to a service handler. The
 * connection object (cl_com_connection_t) must be initalized with a call
 * to cl_com_setup_xxx_connection (e.g. cl_com_setup_tcp_connection() for
 * a CL_CT_TCP connection which is using tcp/ip for transport)
 *
 * @param connection pointer to a connection object
 * @param timeout timeout for connection establishment
 * @param remote_endpoint the service to connect to - host, component name and
 *        id, which used to be three separate parameters
 * @param local_endpoint who we announce ourselves as
 *
 * @return CL_COMM_XXXX error value or CL_RETVAL_OK for no errors
 *
 * @see #cl_com_close_connection, `cl_com_setup_tcp_connection()`
 */
int cl_com_open_connection(cl_com_connection_t *connection, int timeout, cl_com_endpoint_t *remote_endpoint,
                           cl_com_endpoint_t *local_endpoint) {
   int retval = CL_RETVAL_UNKNOWN;

   /* check parameters and duplicate */
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection->connection_state != CL_DISCONNECTED &&
       connection->connection_state != CL_OPENING) {
      CL_LOG(CL_LOG_ERROR, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_INFO,"connection state:    ",cl_com_get_connection_state(connection));
   CL_LOG_STR(CL_LOG_INFO,"connection sub state:",cl_com_get_connection_sub_state(connection));
#endif

   /* starting this function the first time */
   if (connection->connection_state == CL_DISCONNECTED) {
      if (remote_endpoint == nullptr ||
          local_endpoint == nullptr) {
         CL_LOG(CL_LOG_ERROR, "endpoint pointer parameter not initialized");
         return CL_RETVAL_PARAMS;
      }

      /* check endpoint structure pointer to be free */
      if (connection->local != nullptr ||
          connection->remote != nullptr) {
         CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }

      /* copy the endpoint structures */
      connection->remote = cl_com_dup_endpoint(remote_endpoint);
      connection->local = cl_com_dup_endpoint(local_endpoint);

      /* check new endpoints */
      if (connection->remote == nullptr || connection->local == nullptr) {
         cl_com_free_endpoint(&(connection->remote));
         cl_com_free_endpoint(&(connection->local));
         CL_LOG(CL_LOG_ERROR, "malloc() error");
         return CL_RETVAL_MALLOC;
      }

      /* check comp ids */
      if (connection->remote->comp_id == 0) {
         cl_com_free_endpoint(&(connection->remote));
         cl_com_free_endpoint(&(connection->local));
         CL_LOG(CL_LOG_ERROR, "remote endpoint id can not be 0");
         return CL_RETVAL_PARAMS;
      }

      /* init connection */
      connection->data_write_flag = CL_COM_DATA_NOT_READY;
      connection->data_read_flag = CL_COM_DATA_NOT_READY;
      connection->service_handler_flag = CL_COM_CONNECTION;

      connection->connection_state = CL_OPENING;
      connection->connection_sub_state = CL_COM_OPEN_INIT;
      connection->was_opened = true;
   }

   /* try to connect (open connection) */
   if (connection->connection_state == CL_OPENING) {
      int connect_port = 0;
      int tcp_port = 0;
      cl_xml_connection_autoclose_t autoclose = CL_CM_AC_UNDEFINED;

      /* set connection autoclose mode
         set connection connect port   */
      if ((retval = cl_com_connection_get_connect_port(connection, &connect_port)) != CL_RETVAL_OK) {
         return retval;
      }

      if (connect_port <= 0) {
         /* The connection has no port set, try to find out correct port */
         if (cl_com_get_known_endpoint_port(connection->remote, &tcp_port) == CL_RETVAL_OK) {
            if ((retval = cl_com_connection_set_connect_port(connection, tcp_port)) != CL_RETVAL_OK) {
               CL_LOG(CL_LOG_ERROR, "could not set connect port");
               return retval;
            }
            CL_LOG_INT(CL_LOG_INFO, "using port:", (int) tcp_port);
         } else {
            CL_LOG(CL_LOG_ERROR, "endpoint port not found");
         }


         if (cl_com_get_known_endpoint_autoclose_mode(connection->remote, &autoclose) == CL_RETVAL_OK) {
            if (autoclose == CL_CM_AC_ENABLED) {
               connection->auto_close_type = autoclose;
            }
            switch (connection->auto_close_type) {
               case CL_CM_AC_ENABLED:
                  CL_LOG(CL_LOG_INFO, "autoclose is enabled");
                  break;
               case CL_CM_AC_DISABLED:
                  CL_LOG(CL_LOG_INFO, "autoclose is disabled");
                  break;
               default:
                  CL_LOG(CL_LOG_INFO, "unexpected autoclose value");
            }
         } else {
            CL_LOG(CL_LOG_ERROR, "endpoint autoclose mode not found");
         }
      }

      /* check if connection count is reached */
      if (connection->handler != nullptr) {
         if (connection->handler->max_connection_count_reached) {
            CL_LOG(CL_LOG_WARNING, cl_get_error_text(CL_RETVAL_MAX_CON_COUNT_REACHED));
            return CL_RETVAL_UNCOMPLETE_WRITE;  /* wait till connection count is ok */
         }
      }

      switch (connection->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            connection->connection_type = CL_COM_SEND_RECEIVE;

            retval = cl_com_tcp_open_connection(connection, timeout);
            if (retval == CL_RETVAL_OK) {
               /* OK set follow state */
               connection->connection_state = CL_CONNECTING;
               connection->connection_sub_state = CL_COM_SEND_INIT;
               connection->data_write_flag = CL_COM_DATA_READY;
            } else if (retval != CL_RETVAL_UNCOMPLETE_WRITE) {
               CL_LOG(CL_LOG_ERROR, "connect error");
               connection->connection_type = CL_COM_UNDEFINED;
            }
            return retval;
         }
         case CL_CT_UNDEFINED: {
            CL_LOG(CL_LOG_ERROR, "undefined framework type");
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
   }
   return retval;
}

/**
 * @brief Cleanup a connection
 *
 * This wrapper function will call the correct cl_com_xxx_close_connection()
 * function for the selected framework. The called function must free
 * the memory for the connection->com_private pointer.
 *
 * The received and the send message list of the connection are emptied, each under its own list lock (held by a
 * scoped guard and released before the list is freed). Both are ocs::comm::MessageList objects, whose lock
 * cannot fail.
 *
 * @param connection pointer to a cl_com_connection_t structure
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see `cl_com_setup_tcp_connection()`
 */
/* connection_list must be locked */
int cl_com_close_connection(cl_com_connection_t **connection) {
   int retval = CL_RETVAL_OK;
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*connection != nullptr) {
      cl_com_message_t *message = nullptr;

      CL_LOG(CL_LOG_INFO, "CLOSING CONNECTION");
#if CL_DO_COMMUNICATION_DEBUG
      cl_dump_connection(*connection);
#endif

      /* rcv messages list */
      if ((*connection)->received_message_list != nullptr) {
         ocs::comm::MessageList::Lock received_list_lock = (*connection)->received_message_list->lock();
         while ((message = (*connection)->received_message_list->take_first(received_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_READY) {
               CL_LOG(CL_LOG_ERROR, "unread message for this connection in received message list");
            } else {
               CL_LOG(CL_LOG_WARNING, "uncompled received message in received messages list");
               CL_LOG_INT(CL_LOG_WARNING, "message state:", message->message_state);
            }
            /* delete elem */
            CL_LOG(CL_LOG_ERROR, "deleting message");
            cl_com_free_message(&message);
         }
         received_list_lock.unlock();
         delete (*connection)->received_message_list;
         (*connection)->received_message_list = nullptr;
      }

      /* snd messages list */
      if ((*connection)->send_message_list != nullptr) {
         ocs::comm::MessageList::Lock send_list_lock = (*connection)->send_message_list->lock();
         while ((message = (*connection)->send_message_list->take_first(send_list_lock)) != nullptr) {
            CL_LOG(CL_LOG_ERROR, "unsent message for this connection in send message list");
            CL_LOG_INT(CL_LOG_WARNING, "message state:", message->message_state);

            /* delete elem */
            CL_LOG(CL_LOG_ERROR, "deleting message");
            cl_com_free_message(&message);
         }
         send_list_lock.unlock();
         delete (*connection)->send_message_list;
         (*connection)->send_message_list = nullptr;
      }

      cl_com_free_endpoint(&((*connection)->remote));
      cl_com_free_endpoint(&((*connection)->local));
      cl_com_free_endpoint(&((*connection)->client_dst));

      sge_free(&((*connection)->data_read_buffer));
      sge_free(&((*connection)->data_write_buffer));
      sge_free(&((*connection)->read_gmsh_header));
      (*connection)->data_flow_type = CL_CM_CT_UNDEFINED;

      sge_free(&((*connection)->client_host_name));
      sge_free(&((*connection)->crm_state_error));
      sge_free(&((*connection)->statistic));

      switch ((*connection)->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            retval = cl_com_tcp_close_connection(connection);
            break;
         }
         case CL_CT_UNDEFINED: {
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
      (*connection)->handler = nullptr;
      /* com_private is set to nullptr by cl_com_tcp_close_connection() */
      sge_free(connection);
      return retval;
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }
   return CL_RETVAL_PARAMS;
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
   const auto close_state = [handle, timeout_flag, &now, &ret_val](cl_com_connection_t *connection) noexcept {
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

            if (connection->received_message_list->size() == 0 &&
                connection->send_message_list->size() == 0 &&
                connection->connection_sub_state == CL_COM_DONE) {
               connection->connection_state = CL_CLOSING;
               connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
               CL_LOG(CL_LOG_INFO, "setting connection state to close this connection");
            } else {
               if (connection->connection_close_time.tv_sec <= now.tv_sec || timeout_flag) {
                  CL_LOG(CL_LOG_ERROR, "close connection timeout - shutdown of connection");
                  connection->connection_state = CL_CLOSING;
                  connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  CL_LOG(CL_LOG_INFO, "setting connection state to close this connection");
               } else {
                  CL_LOG(CL_LOG_INFO, "waiting for connection close handshake");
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
                  CL_LOG(CL_LOG_WARNING, "got connection transfer timeout ...");
                  if (connection->connection_state == CL_CONNECTED) {
                     if (connection->was_opened) {
                        CL_LOG(CL_LOG_WARNING, "client connection ignores connection transfer timeout");
                     } else {
                        CL_LOG_STR_STR_INT(CL_LOG_WARNING, "connection timeout! Shutdown connection to:",
                                           connection->remote->comp_host,
                                           connection->remote->comp_name,
                                           (int) connection->remote->comp_id);
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     }
                  } else {
                     CL_LOG(CL_LOG_WARNING, "closing unconnected connection object");
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                  }
               }
                  break;
               case CL_CM_CT_STREAM: {
                  CL_LOG(CL_LOG_INFO, "ignore connection transfer timeout for stream connection");
                  if (connection->remote != nullptr) {
                     CL_LOG_STR(CL_LOG_INFO, "component host:", connection->remote->comp_host);
                     CL_LOG_STR(CL_LOG_INFO, "component name:", connection->remote->comp_name);
                     CL_LOG_INT(CL_LOG_INFO, "component id:  ", (int) connection->remote->comp_id);
                  }
               }
                  break;
               case CL_CM_CT_UNDEFINED: {
                  CL_LOG(CL_LOG_WARNING, "got connection transfer timeout for undefined connection type");
                  if (connection->local != nullptr) {
                     if (connection->local->comp_host != nullptr) {
                        CL_LOG_STR(CL_LOG_WARNING, "closing local connection object", connection->local->comp_host);
                     }
                     if (connection->local->comp_name != nullptr) {
                        CL_LOG_STR(CL_LOG_WARNING, "component name:", connection->local->comp_name);
                     }
                     CL_LOG_INT(CL_LOG_WARNING, "component id:  ", (int) connection->local->comp_id);
                  } else {
                     CL_LOG(CL_LOG_WARNING, "removing undefined connection object");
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
            ret_val = cl_com_connection_complete_shutdown(connection);
            if (ret_val != CL_RETVAL_OK) {
               if (connection->connection_close_time.tv_sec <= now.tv_sec ||
                   timeout_flag) {
                  CL_LOG(CL_LOG_ERROR, "close connection timeout - skipping another connection shutdown");
                  connection->connection_sub_state = CL_COM_SHUTDOWN_DONE;
               } else {
                  if (ret_val == CL_RETVAL_UNCOMPLETE_READ || ret_val == CL_RETVAL_UNCOMPLETE_WRITE) {
                     CL_LOG_STR(CL_LOG_INFO, "cl_com_connection_complete_shutdown() returned:",
                                cl_get_error_text(ret_val));
                     return false; /* skip this connection this time */
                  }
                  CL_LOG_STR(CL_LOG_ERROR, "skipping another connection shutdown, last one returned:",
                             cl_get_error_text(ret_val));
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
            CL_LOG(CL_LOG_INFO, "connection is selected, will not remove now!");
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
   const std::vector<cl_com_connection_t *> to_close = handle->connection_list->take_if(connection_list_lock,
                                                                                         close_state);
   connection_list_lock.unlock();

   /* ATTENTION: This code is executed without having the connection list lock !!! */
   if (!to_close.empty()) {
      // lock order: messages ready mutex, received message queue, received message list (@ref commlib_lock_order)
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
      ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
      for (cl_com_connection_t *connection : to_close) {
         cl_com_message_t *message = nullptr;
         ocs::comm::MessageList::Lock received_list_lock = connection->received_message_list->lock();
         while ((message = connection->received_message_list->take_first(received_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_READY) {
               /* decrease counter for ready messages */
               handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
               handle->received_message_queue->remove_first(received_queue_lock, connection);
            }
            CL_LOG(CL_LOG_ERROR, "deleting unread message for connection");
            cl_com_free_message(&message);
         }
         received_list_lock.unlock();

         /* remove all messages from send_message_list */
         ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
         while ((message = connection->send_message_list->take_first(send_list_lock)) != nullptr) {
            CL_LOG(CL_LOG_ERROR, "deleting unsend message for connection");
            cl_com_free_message(&message);
         }
         send_list_lock.unlock();

         /* close connection and free stuff */
         if ((ret_val = cl_com_close_connection(&connection)) != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "error closing connection");
         }
      }
      received_queue_lock.unlock();
   }
   return ret_val;
}

/** @brief The port a service connection listens on
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_get_service_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_service_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The remote port a client connected from
 *
 * What makes reserved port security checkable: a port below 1024 means the
 * peer was privileged when it connected.
 *
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_get_client_socket_in_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_client_socket_in_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The socket behind a connection
 * @param connection the connection
 * @param fd receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_get_fd(cl_com_connection_t *connection, int *fd) {
   int ret_val = CL_RETVAL_PARAMS;
   if (fd == nullptr || connection == nullptr) {
      return ret_val;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         ret_val = cl_com_tcp_get_fd(connection, fd);
         break;
      }
      case CL_CT_UNDEFINED: {
         ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;
         break;
      }
   }

   if (ret_val == CL_RETVAL_OK && (*fd < 0)) {
      CL_LOG_INT(CL_LOG_ERROR, "got no valid port: ", *fd);
      ret_val = CL_RETVAL_NO_PORT_ERROR;
   }
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_WARNING, "Cannot get fd for connection:", cl_get_error_text(ret_val));
   }
   return ret_val;
}

/**
 * @brief Return the IP address of a connection as string.
 *
 * Returns a string containing the formatted IP (v4) address
 * for a given client connection.
 * The function retrieves the IP address via getpeername() from the
 * connection's file handle and formats it as string via inet_ntop().
 * It is copied into a dstring provided by the caller.
 * If the connection or the file handle is not valid, "not connected"
 * is returned.
 *
 * @param connection - the commlib connection object
 * @param dstr       - dstring holding the result
 * @return           - a pointer to the formatted IP address
 */
const char *cl_com_connection_get_ip(cl_com_connection_t *connection, dstring *dstr) {
   const char *ret = "not connected";
   int fd = -1;
   if (cl_com_connection_get_fd(connection, &fd) == CL_RETVAL_OK) {
      struct sockaddr_in peer_addr;
      socklen_t len = sizeof(peer_addr);
      if (getpeername(fd, (struct sockaddr *)&peer_addr, &len) == 0) {
         char ip_buf[INET_ADDRSTRLEN];
         inet_ntop(AF_INET, &peer_addr.sin_addr, ip_buf, sizeof(ip_buf));
         // ip_buf now holds e.g. "192.168.1.42"
         ret = sge_dstring_copy_string(dstr, ip_buf);
      }
   }

   return ret;
}

/** @brief The port a connection connects to
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_get_connect_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_connect_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief Set the port a connection connects to
 * @param connection the connection
 * @param port the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_set_connect_port(cl_com_connection_t *connection, int port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_set_connect_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief Release a statistics block
 * @param statistic the block, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_handle_statistic(cl_com_handle_statistic_t **statistic) {

   if (statistic == nullptr || *statistic == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((*statistic)->application_info != nullptr) {
      sge_free(&((*statistic)->application_info));
   }
   sge_free(statistic);
   return CL_RETVAL_OK;

}

/** @brief Release a resolver result
 * @param hostent_p the result, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_hostent(cl_com_hostent_t **hostent_p) {  /* CR check */

   if (hostent_p == nullptr || *hostent_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* free hostent structure */
   sge_free_hostent(&((*hostent_p)->he));

   /* finally free the struct */
   sge_free(hostent_p);
   return CL_RETVAL_OK;
}

/** @brief Release a host cache entry
 * @param hostspec the entry, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_hostspec(cl_com_host_spec_t **hostspec) {

   if (hostspec == nullptr || *hostspec == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   cl_com_free_hostent(&((*hostspec)->hostent));
   if ((*hostspec)->hostent != nullptr) {
      CL_LOG(CL_LOG_ERROR, "could not free hostent structure");
   }

   sge_free(&((*hostspec)->unresolved_name));
   sge_free(&((*hostspec)->resolved_name));
   sge_free(&((*hostspec)->in_addr));
   sge_free(hostspec);
   return CL_RETVAL_OK;
}

/** @brief The name of a resolver error code
 * @param h_error the `h_errno` value
 * @return its name, or nullptr for a code that is not known
 */
char *cl_com_get_h_error_string(int h_error) {

   if (h_error == HOST_NOT_FOUND) {
      return strdup("h_errno = HOST_NOT_FOUND");
   } else if (h_error == TRY_AGAIN) {
      return strdup("h_errno = TRY_AGAIN");
   } else if (h_error == NO_RECOVERY) {
      return strdup("h_errno = NO_RECOVERY");
   } else if (NO_DATA == NO_ADDRESS && h_error == NO_DATA) {
      return strdup("h_errno = NO_DATA or NO_ADDRESS");
   } else if (h_error == NO_DATA) {
      return strdup("h_errno = NO_DATA");
   } else if (h_error == NO_ADDRESS) {
      return strdup("h_errno = NO_ADDRESS");
   }
   return nullptr;
}

/** @brief Resolve the local host
 * @param unique_hostname receives the canonical name; the caller frees it
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_gethostname(char **unique_hostname, struct in_addr *copy_addr, struct hostent **he_copy,
                       int *system_error_value) {  /* CR check */

   char localhostname[CL_MAXHOSTNAMELEN + 1];

   errno = 0;
   if (gethostname(localhostname, CL_MAXHOSTNAMELEN) != 0) {
      if (system_error_value != nullptr) {
         *system_error_value = errno;
      }
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_LOCAL_HOSTNAME_ERROR));
      return CL_RETVAL_LOCAL_HOSTNAME_ERROR;
   }
   CL_LOG_STR(CL_LOG_DEBUG, "local gethostname() returned: ", localhostname);
   return cl_com_cached_gethostbyname(localhostname, unique_hostname, copy_addr, he_copy, system_error_value);
}

static int cl_com_gethostbyname(const char *hostname_unresolved, cl_com_hostent_t **hostent, int *system_error) {
   struct in_addr tmp_addr;
   struct hostent *he = nullptr;
   char *hostname = nullptr;
   cl_com_hostent_t *hostent_p = nullptr;
   int ret_val = CL_RETVAL_OK;
   bool do_free_host = false;

   /* check parameters */
   if (hostent == nullptr || *hostent != nullptr || hostname_unresolved == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   /* check if the incoming hostname is an ip address string */
   if (cl_com_is_ip_address_string(hostname_unresolved, &tmp_addr)) {
      cl_com_hostent_t *tmp_hostent = nullptr;
      CL_LOG(CL_LOG_INFO, "got ip address string as host name argument");
      ret_val = cl_com_gethostbyaddr(&tmp_addr, &tmp_hostent, nullptr);
      if (ret_val == CL_RETVAL_OK) {
         hostname = strdup(tmp_hostent->he->h_name);
         cl_com_free_hostent(&tmp_hostent);
         if (hostname == nullptr) {
            ret_val = CL_RETVAL_MALLOC;
         }
      }
      if (ret_val != CL_RETVAL_OK) {
         if (hostname != nullptr) {
            sge_free(&hostname);
         }
         return ret_val;
      }
      do_free_host = true;
      CL_LOG_STR(CL_LOG_INFO, "ip address string  :", hostname_unresolved);
      CL_LOG_STR(CL_LOG_INFO, "resulting host name:", hostname);
   } else {
      hostname = (char *) hostname_unresolved;
   }

   /* was there a malloc() error */
   if (hostname == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   /* get memory for cl_com_hostent_t struct */
   hostent_p = (cl_com_hostent_t *) sge_malloc(sizeof(cl_com_hostent_t));   // terminates on out of memory (CS-3105)
   hostent_p->he = nullptr;

   /* use sge_gethostbyname() */
   he = sge_gethostbyname(hostname, system_error);
   if (he == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      cl_com_free_hostent(&hostent_p);       /* could not find host */
      if (do_free_host) {
         sge_free(&hostname);
      }
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   } else {
      hostent_p->he = he;
   }

   if (hostent_p->he->h_addr == nullptr) {
      cl_com_free_hostent(&hostent_p);
      if (do_free_host) {
         sge_free(&hostname);
      }
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }

   *hostent = hostent_p;
#if CL_DO_COMMUNICATION_DEBUG
   cl_com_print_host_info(hostent_p);
#endif
   if (do_free_host) {
      sge_free(&hostname);
   }
   return CL_RETVAL_OK;
}

static int cl_com_gethostbyaddr(struct in_addr *addr, cl_com_hostent_t **hostent, int *system_error_retval) {

   struct hostent *he = nullptr;
   cl_com_hostent_t *hostent_p = nullptr;

   /* check parameters */
   if (hostent == nullptr || *hostent != nullptr || addr == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   /* get memory for cl_com_hostent_t struct */
   hostent_p = (cl_com_hostent_t *) sge_malloc(sizeof(cl_com_hostent_t));   // terminates on out of memory (CS-3105)
   hostent_p->he = nullptr;

   he = sge_gethostbyaddr(addr, system_error_retval);

   if (he == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      cl_com_free_hostent(&hostent_p);       /* could not find host */
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   } else {
      hostent_p->he = he;
   }

   if (hostent_p->he->h_addr == nullptr) {
      cl_com_free_hostent(&hostent_p);
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }

   *hostent = hostent_p;
#if CL_DO_COMMUNICATION_DEBUG
   cl_com_print_host_info(hostent_p);
#endif
   return CL_RETVAL_OK;
}

static int cl_com_dup_host(char **host_dest, const char *source, cl_host_resolve_method_t method, const char *domain) {

   int retval = CL_RETVAL_OK;
   bool is_static_buffer = false;
   char *the_dot = nullptr;

   if (host_dest == nullptr || source == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*host_dest != nullptr) {
      is_static_buffer = true;
   }

   switch (method) {
      case CL_SHORT:
         if ((the_dot = strchr((char *)source, '.')) != nullptr) {
            int size = the_dot - source;
            if (!is_static_buffer) {
               *host_dest = sge_malloc(sizeof(char) * (size + 1));
            }
            sge_strlcpy(*host_dest, source, size + 1);
         } else {
            if (!is_static_buffer) {
               *host_dest = strdup(source);
            } else {
               *host_dest = strcpy(*host_dest, source);
            }
         }
         retval = CL_RETVAL_OK;
         break;
      case CL_LONG: {
         unsigned long hostlen = strlen(source);
         the_dot = strchr((char *)source, '.');

         if (the_dot == nullptr) {
            if (domain == nullptr) {
               CL_LOG(CL_LOG_ERROR, "can't dup host with domain name without default domain");
               /* error copy host without domain name , host is short */
               if (!is_static_buffer) {
                  *host_dest = (char *) sge_malloc(sizeof(char) * (hostlen + 1));
               }

               sge_strlcpy(*host_dest, source, hostlen + 1);
            } else {
               /* length = hostlength + domainlength + '.' */
               unsigned long length = hostlen + strlen(domain) + 1;
               unsigned long domain_counter = 0;
               unsigned long counter = 0;
               /* we have a short hostname, add the default domain */
               if (!is_static_buffer) {
                  *host_dest = (char *) sge_malloc(sizeof(char) * (length + 1));
               }
               for (counter = 0; counter < hostlen; counter++) {
                  (*host_dest)[counter] = source[counter];
               }
               (*host_dest)[hostlen] = '.';
               for (counter = hostlen + 1; counter < length; counter++) {
                  (*host_dest)[counter] = domain[domain_counter++];
               }
               (*host_dest)[length] = 0;
            }
         } else {
            /* we have a long hostname, return original name */
            if (!is_static_buffer) {
               *host_dest = (char *) sge_malloc(sizeof(char) * (hostlen + 1));
            }

            sge_strlcpy(*host_dest, source, hostlen + 1);
         }
         retval = CL_RETVAL_OK;
      }
         break;
      default:
         CL_LOG(CL_LOG_ERROR, "unexpected hostname resolve method");
         retval = CL_RETVAL_UNKNOWN;
         break;
   }
   return retval;
}

/** @brief Tell whether a cached host name is the host being forgotten
 *
 * @param name      a name of a cache entry, may be nullptr
 * @param wanted    the name of the host being forgotten, already in the compare form
 * @param method    the resolve method of the host list
 * @param domain    the default domain of the host list, may be nullptr
 * @return true if the names denote the same host
 */
static bool cl_com_host_list_name_matches(const char *name, const char *wanted,
                                          cl_host_resolve_method_t method, const char *domain) {
   if (name == nullptr) {
      return false;
   }
   char *compare_name = nullptr;
   if (cl_com_dup_host(&compare_name, name, method, domain) != CL_RETVAL_OK) {
      return false;
   }
   bool matches = compare_name != nullptr && strcasecmp(compare_name, wanted) == 0;
   sge_free(&compare_name);
   return matches;
}

/** @brief Remove a host from the host name cache of the commlib
 *
 * Removes every entry the host left in the cache: the entries looked up by its name and the
 * entries looked up by its address, which hold the name the address resolved to. An address
 * which the host's name resolved to is dropped as well, whatever name it resolved to, so that
 * a new host using the address is resolved again at its first connection.
 *
 * Without this, a name stays cached until the entry is resolved again after the update time of
 * the cache, and a new host which takes over the address of a removed one is refused until then:
 * the name the address resolves to does not match the name the new host announces.
 *
 * Removing an entry is always safe, the next lookup of the name or address resolves it again.
 * A refresh of the cache which is resolving entries at the same time puts its copy of the list
 * back when it is done, and with it the removed entries; they are then dropped or resolved again
 * after the update time as before.
 *
 * The host list is locked by a scoped guard for the whole function.
 *
 * @param hostname the name of the host
 * @param removed  if not nullptr, set to the number of removed entries
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS or CL_RETVAL_MALLOC
 */
int cl_com_host_list_forget_host(const char *hostname, int *removed) {
   if (removed != nullptr) {
      *removed = 0;
   }
   if (hostname == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      // no cache, nothing to forget
      return CL_RETVAL_OK;
   }

   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   char *wanted = nullptr;
   const int ret_val = cl_com_dup_host(&wanted, hostname, config.resolve_method, config.domain());
   if (ret_val != CL_RETVAL_OK || wanted == nullptr) {
      return ret_val != CL_RETVAL_OK ? ret_val : CL_RETVAL_MALLOC;
   }
   const auto matches = [&config, wanted](const cl_com_host_spec_t &spec) {
      return cl_com_host_list_name_matches(spec.unresolved_name, wanted, config.resolve_method, config.domain()) ||
             cl_com_host_list_name_matches(spec.resolved_name, wanted, config.resolve_method, config.domain());
   };

   // first the entries of the name, and the addresses they hold
   std::vector<in_addr_t> addresses;
   for (const ocs::comm::HostSpecPtr &spec : host_list->entries(host_list_lock)) {
      if (spec->in_addr != nullptr && matches(*spec)) {
         addresses.push_back(spec->in_addr->s_addr);
      }
   }

   // then remove every entry which holds the name or one of these addresses
   const std::size_t count = host_list->remove_if(host_list_lock, [&](const cl_com_host_spec_t &spec) {
      bool forget = matches(spec);
      if (!forget && spec.in_addr != nullptr) {
         forget = std::find(addresses.begin(), addresses.end(), spec.in_addr->s_addr) != addresses.end();
      }
      if (forget) {
         if (spec.unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_INFO, "removing host entry:", spec.unresolved_name);
         } else {
            CL_LOG_STR(CL_LOG_INFO, "removing address entry of host:",
                       spec.resolved_name != nullptr ? spec.resolved_name : "(unresolved)");
         }
      }
      return forget;
   });
   host_list_lock.unlock();
   sge_free(&wanted);

   if (removed != nullptr) {
      *removed = static_cast<int>(count);
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Choose short or fully qualified host comparison
 *
 * The host list is locked by a scoped guard while its data is changed.
 *
 * @param method which
 * @param local_domain_name the domain to strip for short comparison
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_set_resolve_method(cl_host_resolve_method_t method, char *local_domain_name) {
   if (local_domain_name == nullptr && method == CL_LONG) {
      CL_LOG(CL_LOG_WARNING, "can't compare short host names without default domain when method is CL_LONG");
   }
   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      CL_LOG(CL_LOG_WARNING, "communication library setup error");
      return CL_RETVAL_PARAMS;
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   config.local_domain_name = local_domain_name != nullptr ? local_domain_name : "";
   if (config.domain() != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "using local domain name:", config.domain());
   } else {
      CL_LOG(CL_LOG_INFO, "no local domain specified");
   }

   config.resolve_method = method;
   switch (config.resolve_method) {
      case CL_SHORT:
         CL_LOG(CL_LOG_INFO, "using short hostname for host compare operations");
         break;
      case CL_LONG:
         CL_LOG(CL_LOG_INFO, "using long hostname for host compare operations");
         break;
      default:
         CL_LOG(CL_LOG_ERROR, "undefined resolving method");
         break;
   }
   host_list_lock.unlock();
   return CL_RETVAL_OK;
}

/** @def CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE
 * @brief Stack buffer #cl_com_compare_hosts uses before it allocates
 *
 * Host name comparison is on the path of every connection, so the common case
 * is kept off the heap; longer names fall back to an allocation.
 *
 * @note Defined inside the body of #cl_com_compare_hosts, hence the file
 *       scope block.
 */

/** @brief Are these the same host?
 *
 * Compares according to the configured resolve method - short names up to the
 * first dot, or fully qualified. This is why two spellings of one host do not
 * produce two endpoints.
 *
 * The host list is locked by a scoped guard only while the resolve method and the domain are copied.
 *
 * @param host1 one name
 * @param host2 the other
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_compare_hosts(const char *host1, const char *host2) {
#define CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE 512

   int retval = CL_RETVAL_UNKNOWN;
   char *malloc_hostbuf1 = nullptr;
   char *malloc_hostbuf2 = nullptr;
   char *hostbuf1 = nullptr;
   char *hostbuf2 = nullptr;
   std::shared_ptr<ocs::comm::HostList> host_list;
   cl_host_resolve_method_t resolve_method;
   char *local_domain_name = nullptr;
   int domain_length = 0;
   char fixed_host_buffer1[CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE];
   char fixed_host_buffer2[CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE];

   if (host1 == nullptr || host2 == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      CL_LOG(CL_LOG_WARNING, "communication library setup error, just do strcasecmp()");
      if (strcasecmp(host1, host2) == 0) {
         return CL_RETVAL_OK;
      } else {
         return CL_RETVAL_UNKNOWN;
      }
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);
   resolve_method = config.resolve_method;
   if (config.domain() != nullptr) {
      local_domain_name = strdup(config.domain());
      if (local_domain_name == nullptr) {
         return CL_RETVAL_MALLOC;
      }
      domain_length = strlen(local_domain_name);
   }
   host_list_lock.unlock();

   if (domain_length + strlen(host1) + 2 < CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE) {
      malloc_hostbuf1 = fixed_host_buffer1;
      if ((retval = cl_com_dup_host(&malloc_hostbuf1, host1, resolve_method, local_domain_name)) != CL_RETVAL_OK) {
         sge_free(&local_domain_name);
         return retval;
      }
      malloc_hostbuf1 = nullptr;
      hostbuf1 = fixed_host_buffer1;
   } else {
      if ((retval = cl_com_dup_host(&malloc_hostbuf1, host1, resolve_method, local_domain_name)) != CL_RETVAL_OK) {
         sge_free(&local_domain_name);
         return retval;
      }
      hostbuf1 = malloc_hostbuf1;
   }


   if (domain_length + strlen(host2) + 2 < CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE) {
      malloc_hostbuf2 = fixed_host_buffer2;
      if ((retval = cl_com_dup_host(&malloc_hostbuf2, host2, resolve_method, local_domain_name)) != CL_RETVAL_OK) {
         if (malloc_hostbuf1) {
            sge_free(&malloc_hostbuf1);
         }
         sge_free(&local_domain_name);
         return retval;
      }
      malloc_hostbuf2 = nullptr;
      hostbuf2 = fixed_host_buffer2;
   } else {
      if ((retval = cl_com_dup_host(&malloc_hostbuf2, host2, resolve_method, local_domain_name)) != CL_RETVAL_OK) {
         if (malloc_hostbuf1) {
            sge_free(&malloc_hostbuf1);
         }
         sge_free(&local_domain_name);
         return retval;
      }
      hostbuf2 = malloc_hostbuf2;
   }

   if (local_domain_name) {
      sge_free(&local_domain_name);
   }

#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_DEBUG,"compareing host 1:", hostbuf1);
   CL_LOG_STR(CL_LOG_DEBUG,"compareing host 2:", hostbuf2);
#endif
   if (strcasecmp(hostbuf1, hostbuf2) == 0) {   /* hostname compare OK */
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG(CL_LOG_DEBUG,"hosts are equal");
#endif
      retval = CL_RETVAL_OK;
   } else {
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG(CL_LOG_DEBUG,"hosts are NOT equal");
#endif
      retval = CL_RETVAL_UNKNOWN;
   }

   if (malloc_hostbuf1) {
      sge_free(&malloc_hostbuf1);
   }
   if (malloc_hostbuf2) {
      sge_free(&malloc_hostbuf2);
   }
   return retval;
}

/**
 * @brief Whether a host name is an IPv4 address in dotted decimal form
 *
 * Uses inet_pton() since CS-3423: exactly four decimal octets. inet_addr() also took the short and the hex and
 * octal forms ("127.1", "0x7f.0.0.1", "010.0.0.1" as 8.0.0.1), and could not tell 255.255.255.255 from an error,
 * which a sscanf() of the four numbers had to sort out; it took "255.255.255.255x" as well. A name in one of the
 * other forms is now resolved as a host name.
 *
 * @param resolve_hostname the name
 * @param[out] addr receives the address if the name is one
 * @return true if @p resolve_hostname is an IPv4 address
 */
static bool cl_com_is_ip_address_string(const char *resolve_hostname, struct in_addr *addr) {

   if (resolve_hostname == nullptr || addr == nullptr) {
      CL_LOG(CL_LOG_ERROR, "got nullptr pointer for hostname parameter");
      return false;
   }

   if (inet_pton(AF_INET, resolve_hostname, addr) != 1) {
      return false;
   }
   if (addr->s_addr == INADDR_BROADCAST) {
      CL_LOG(CL_LOG_WARNING, "got ip address 255.255.255.255 as host name!");
   }
   return true;
}

/* Derives an IPv4 address from a host name that encodes it.
 *
 * The format is walked alongside the name: an ordinary character has to match, "%d"
 * takes one octet, "%%" matches a percent sign. Both have to run out together, so a
 * name that merely begins like the format is not accepted.
 *
 * The format is deliberately not handed to sscanf. It comes out of a configuration
 * file, and a function that reads its arguments from a format string would let that
 * file reach the stack. Walking it here costs a few lines and leaves nothing to
 * reason about.
 *
 * Returns true when the name fits the format and yields four octets.
 */
static bool cl_com_address_from_hostname(const char *hostname, const char *format,
                                         struct in_addr *addr) {
   const char *name_pos = hostname;
   const char *format_pos = format;
   unsigned long octet[4];
   int count = 0;

   while (*format_pos != '\0') {
      if (*format_pos == '%' && *(format_pos + 1) == 'd') {
         if (count >= 4 || isdigit((unsigned char) *name_pos) == 0) {
            return false;
         }

         unsigned long value = 0;
         int digits = 0;
         while (isdigit((unsigned char) *name_pos) != 0 && digits < 3) {
            value = value * 10 + (*name_pos - '0');
            name_pos++;
            digits++;
         }
         if (value > 255) {
            return false;
         }

         octet[count++] = value;
         format_pos += 2;
      } else if (*format_pos == '%' && *(format_pos + 1) == '%') {
         if (*name_pos != '%') {
            return false;
         }
         name_pos++;
         format_pos += 2;
      } else {
         if (*name_pos != *format_pos) {
            return false;
         }
         name_pos++;
         format_pos++;
      }
   }

   if (*name_pos != '\0' || count != 4) {
      return false;
   }

   addr->s_addr = htonl((octet[0] << 24) | (octet[1] << 16) | (octet[2] << 8) | octet[3]);
   return true;
}

/* Builds a hostent for a name and address that were never looked up.
 *
 * A caller asking for a hostent gets one whether the answer came from a name service
 * or from the format, so taking the shortcut stays invisible to it.
 *
 * The struct is assembled on the stack and handed to sge_copy_hostent(), which makes
 * the allocation match what sge_free_hostent() expects without repeating it here.
 *
 * Returns a hostent the caller owns, or nullptr.
 */
static struct hostent *cl_com_make_hostent(const char *name, const struct in_addr *addr) {
   struct in_addr addr_copy = *addr;
   char *addr_list[2] = {(char *) &addr_copy, nullptr};
   char *aliases[1] = {nullptr};
   struct hostent he{};

   he.h_name = (char *) name;
   he.h_aliases = aliases;
   he.h_addrtype = AF_INET;
   he.h_length = sizeof(struct in_addr);
   he.h_addr_list = addr_list;

   return sge_copy_hostent(&he);
}

/* Builds a host name from an address, the way back from cl_com_address_from_hostname().
 *
 * The octets are put into the format in the order they appear, so a name built here is
 * a name that function accepts again.
 *
 * Returns a string the caller owns, or nullptr when the format cannot be filled.
 */
static char *cl_com_hostname_from_address(const struct in_addr *addr, const char *format) {
   const unsigned long host_order = ntohl(addr->s_addr);

   // every "%d" grows to at most three characters, a doubled percent shrinks to one
   const size_t size = strlen(format) + 4 + 1;
   char *name = (char *) sge_malloc(size);
   if (name == nullptr) {
      return nullptr;
   }

   /* The format is a printf format holding exactly four "%d" and no other conversion.
      That is checked by sge_hostname_format_valid() wherever a format is taken in,
      from the bootstrap file and from the environment alike - an unchecked format
      here would decide what snprintf() reads. */
   snprintf(name, size, format, (int) ((host_order >> 24) & 0xff), (int) ((host_order >> 16) & 0xff),
            (int) ((host_order >> 8) & 0xff), (int) (host_order & 0xff));

   return name;
}

/**
 * @brief Whether a debug host list names a host
 *
 * The lists of SGE_COMMLIB_DEBUG_RESOLVE and SGE_COMMLIB_DEBUG_NO_RESOLVE hold host names separated by blanks or
 * commas. A host must match one of them as a whole: a substring match took "node1" for a name in "node10".
 *
 * @param host_list the list, see cl_com_get_resolvable_hosts()
 * @param host the host name
 * @return true if one of the names in the list is @p host
 */
static bool ocs_debug_host_list_contains(const std::string &host_list, const char *const host) {
   if (host_list.empty() || host == nullptr || host[0] == '\0') {
      return false;
   }
   const std::string_view wanted(host);
   for (const std::string_view name : ocs::uti::Tokens(std::string_view(host_list), " \t,")) {
      if (name == wanted) {
         return true;
      }
   }
   return false;
}

/** @brief Resolve a host name, through the cache
 *
 * Resolution is on the path of every connection, so both successes and
 * failures are cached - see #cl_com_host_spec_t.
 *
 * The host list is locked by one scoped guard while the cache is searched and again while a newly resolved
 * entry is appended; the name service is called without the lock. Under the second lock the cache is searched
 * again, and an entry another thread added meanwhile is used instead of adding the name twice (CS-3347). On an
 * error nothing is returned in @p he_copy.
 *
 * @param unresolved_host the name to resolve
 * @param unique_hostname receives the canonical name; the caller frees it
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cached_gethostbyname(const char *unresolved_host, char **unique_hostname, struct in_addr *copy_addr,
                                struct hostent **he_copy, int *system_error_value) {
   cl_com_host_spec_t *elem_host = nullptr;
   std::shared_ptr<ocs::comm::HostList> hostlist;
   char *alias_name = nullptr;
   char *help = nullptr;

   if (unresolved_host == nullptr || unique_hostname == nullptr || *unique_hostname != nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_NO_RESOLVE, fail. */
   if (ocs_debug_host_list_contains(cl_com_get_unresolvable_hosts(), unresolved_host)) {
      CL_LOG_STR(CL_LOG_WARNING, "host is in not resolvable host list:", unresolved_host);
      return CL_RETVAL_GETHOSTNAME_ERROR;
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_RESOLVE, use the hostname as
    * the unique hostname and return success. */
   if (ocs_debug_host_list_contains(cl_com_get_resolvable_hosts(), unresolved_host)) {
      CL_LOG_STR(CL_LOG_WARNING, "host is in only resolvable host list:", unresolved_host);

      *unique_hostname = strdup(unresolved_host);
      if (*unique_hostname == nullptr) {
         return CL_RETVAL_MALLOC;
      }

      /* Problem:
       *
       * copy_addr and he_copy will NOT contain any information
       * ======================================================
       *
       * Reason: Can't assume any IP addr or alias names
       */
      return CL_RETVAL_OK;
   }

   /* A client whose name carries its address does not need to be looked up, which is
    * the point of the format: the names in question are not in any name service. The
    * name is kept as it was announced, so everything downstream sees the client by
    * the identity it gave. */
   if ((help = (char *) cl_commlib_get_address_from_hostname()) != nullptr) {
      struct in_addr derived_addr{};

      if (cl_com_address_from_hostname(unresolved_host, help, &derived_addr)) {
         CL_LOG_STR(CL_LOG_INFO, "address taken from host name:", unresolved_host);

         *unique_hostname = strdup(unresolved_host);
         if (*unique_hostname == nullptr) {
            return CL_RETVAL_MALLOC;
         }

         if (copy_addr != nullptr) {
            copy_addr->s_addr = derived_addr.s_addr;
         }

         if (he_copy != nullptr) {
            *he_copy = cl_com_make_hostent(unresolved_host, &derived_addr);
            if (*he_copy == nullptr) {
               sge_free(unique_hostname);
               return CL_RETVAL_MALLOC;
            }
         }

         return CL_RETVAL_OK;
      }
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      cl_com_hostent_t *myhostent = nullptr;
      int retval;

      CL_LOG(CL_LOG_ERROR, "no global hostlist, resolving without cache");
      retval = cl_com_gethostbyname(unresolved_host, &myhostent, system_error_value);
      if (retval != CL_RETVAL_OK) {
         cl_com_free_hostent(&myhostent);
         return retval;
      }
      *unique_hostname = strdup(myhostent->he->h_name);
      if (*unique_hostname == nullptr) {
         cl_com_free_hostent(&myhostent);
         return CL_RETVAL_MALLOC;
      }
      if (copy_addr != nullptr) {
         memcpy((char *) copy_addr, myhostent->he->h_addr, sizeof(struct in_addr));
      }
      if (he_copy != nullptr) {
         *he_copy = sge_copy_hostent(myhostent->he);
      }
      cl_com_free_hostent(&myhostent);
      return CL_RETVAL_OK;
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      cl_com_host_list_refresh(hostlist.get());
   }


#if 0
   /* CR:
    *
    * enable this code for 1:1 mapping or for virtual host mapping
    * (e.g. my_virtual_hostname real_host_name in alias file )
    *
    * DO NOT FORGET TO ALSO ENABLE A CHECK IN ocs::comm::HostAliasList::add() THAT THE ALIAS IS NOT TAKEN
    */

   if (const auto resolved = hostlist->aliases().resolved_name_of(unresolved_host); resolved) {
      alias_name = strdup(resolved->c_str());
      CL_LOG_STR(CL_LOG_INFO,"unresolved host name is aliased to", alias_name);
   }
#endif

   /* Try to find unresolved hostname in hostlist */
   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();

   elem_host = hostlist->find(host_list_lock, unresolved_host);
   if (elem_host == nullptr && alias_name != nullptr) {
      elem_host = hostlist->find(host_list_lock, alias_name);
   }

   if (elem_host != nullptr) {
      if (alias_name != nullptr) {
         sge_free(&alias_name);
      }
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_DEBUG,"found host in cache, unresolved name:", unresolved_host );
#endif
      if (elem_host->resolved_name == nullptr) {
         return CL_RETVAL_GETHOSTNAME_ERROR;
      }

      if (copy_addr != nullptr && elem_host->hostent != nullptr) {
         memcpy((char *) copy_addr, elem_host->hostent->he->h_addr, sizeof(struct in_addr));
      }
      *unique_hostname = strdup(elem_host->resolved_name);
      if (he_copy != nullptr && elem_host->hostent != nullptr) {
         *he_copy = sge_copy_hostent(elem_host->hostent->he);
      }
      host_list_lock.unlock();

      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   } else {
      /* resolve the host and add the host to cache */
      int retval = CL_RETVAL_OK;
      struct timeval now;
      cl_com_hostent_t *hostent = nullptr;

      if (alias_name == nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "NOT found in cache, unresolved name:", unresolved_host);
      } else {
         CL_LOG_STR(CL_LOG_INFO, "NOT found in cache, aliased name:", alias_name);
      }
      host_list_lock.unlock();

      // terminates on out of memory (CS-3105)
      ocs::comm::HostSpecPtr new_spec(reinterpret_cast<cl_com_host_spec_t *>(sge_malloc(sizeof(cl_com_host_spec_t))));
      cl_com_host_spec_t *hostspec = new_spec.get();

      hostspec->hostent = nullptr;
      hostspec->in_addr = nullptr;
      hostspec->resolved_name = nullptr;
      if (alias_name == nullptr) {
         hostspec->unresolved_name = strdup(unresolved_host);
      } else {
         hostspec->unresolved_name = alias_name;  /* to not free alias_name !!! */
         alias_name = nullptr;
      }
      if (hostspec->unresolved_name == nullptr) {
         return CL_RETVAL_MALLOC;
      }

      retval = cl_com_gethostbyname(hostspec->unresolved_name, &hostent, system_error_value);
      hostspec->hostent = hostent;
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;
      if (hostspec->hostent != nullptr) {
         hostspec->resolved_name = nullptr;
         hostspec->resolved_name = strdup(hostspec->hostent->he->h_name);

         if (hostspec->resolved_name == nullptr) {
            return CL_RETVAL_MALLOC;
         }
         hostspec->in_addr = (struct in_addr *) sge_malloc(sizeof(struct in_addr));
         memcpy(hostspec->in_addr, hostspec->hostent->he->h_addr, sizeof(struct in_addr));
      } else {
         hostspec->resolved_name = nullptr;
      }

      host_list_lock.lock();

      /*
       * The name was resolved without the lock, so another thread may have added it in the meantime. Then its
       * entry is used, and the own result is dropped: adding the name a second time would leave two entries,
       * and the hash table would find only the second one (CS-3347).
       */
      if (cl_com_host_spec_t *other = hostlist->find(host_list_lock, hostspec->unresolved_name); other != nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "another thread added the host to the cache meanwhile:", hostspec->unresolved_name);
         hostspec = other;
      } else {
         hostspec = hostlist->append(host_list_lock, std::move(new_spec));
      }

      if (hostspec->resolved_name == nullptr) {
         return CL_RETVAL_GETHOSTNAME_ERROR;
      }

      if (copy_addr != nullptr && hostspec->hostent != nullptr) {
         memcpy((char *) copy_addr, hostspec->hostent->he->h_addr, sizeof(struct in_addr));
      }
      *unique_hostname = strdup(hostspec->resolved_name);
      if (he_copy != nullptr && hostspec->hostent != nullptr) {
         *he_copy = sge_copy_hostent(hostspec->hostent->he);
      }

      host_list_lock.unlock();
      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   }
#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_DEBUG,"resolved name:", *unique_hostname );
#endif

   // a failing strdup() keeps the resolved name, as before
   char *aliased_name = nullptr;
   if (const auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
      aliased_name = strdup(alias->c_str());
   }
   if (aliased_name != nullptr) {
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_DEBUG,"resolved name aliased to", aliased_name);
#endif
      sge_free(unique_hostname);
      *unique_hostname = aliased_name;
   }

   return CL_RETVAL_OK;
}

/** @brief Read the host alias file into a host list
 *
 * Each line holds a main name and its aliases, separated by blanks, tabs, `,` or `;`; lines starting with `#`
 * are comments. The lines are read with ocs_read_line(), so they can have any length (CS-3409); before, a line
 * longer than 4 * LINE_MAX bytes was split and its rest taken for a line with a main name of its own. Empty
 * lines and the indentation of a line are skipped, so different from before an indented `#` line is a comment
 * too instead of a main name that cannot be resolved. A carriage return separates names anywhere in a line;
 * before, everything after the last one of a line was cut off. A main name that cannot be resolved skips its line. The caller holds the lock of the host list;
 * the aliases are changed in the alias table of the list directly, so that no other commlib lock is taken.
 *
 * @param hostlist the list to fill
 * @param lock the token of the host list lock
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_read_alias_file(ocs::comm::HostList *hostlist, const ocs::comm::HostList::Lock &lock) {
   SGE_STRUCT_STAT sb;
   FILE *fp;
   // '\r' separates as well: the carriage return of a line with DOS line ends is no part of a name
   const char *alias_delemiters = "\n\r\t ,;";
   char printbuf[(2 * CL_MAXHOSTNAMELEN) + 100];

   if (hostlist == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist->set_alias_file_changed(false);

   const std::string &alias_file = hostlist->config(lock).host_alias_file;
   if (alias_file.empty()) {
      CL_LOG(CL_LOG_ERROR, "host alias file is not specified");
      return CL_RETVAL_NO_ALIAS_FILE;
   }
   if (SGE_STAT(alias_file.c_str(), &sb)) {
      CL_LOG(CL_LOG_WARNING, "host alias file is not existing");
      return CL_RETVAL_ALIAS_FILE_NOT_FOUND;
   }
   fp = fopen(alias_file.c_str(), "r");
   if (!fp) {
      CL_LOG(CL_LOG_ERROR, "can't open host alias file");
      return CL_RETVAL_OPEN_ALIAS_FILE_FAILED;
   }

   std::string line;
   while (ocs_read_line(fp, line)) {
      // a NUL byte ends the line, as it did with fgets()
      const char *const alias_file_buffer = line.c_str();
      if (alias_file_buffer[0] == '#') {
         CL_LOG_STR(CL_LOG_INFO, "ignoring comment:", alias_file_buffer);
         continue;
      }

      CL_LOG_STR(CL_LOG_INFO, "line:", alias_file_buffer);
      ocs::uti::Tokenizer tokens{alias_file_buffer, alias_delemiters};
      if (std::optional<std::string> main_name = tokens.next_string()) {
         cl_com_hostent_t *he = nullptr;
         if (cl_com_gethostbyname(main_name->c_str(), &he, nullptr) == CL_RETVAL_OK) {
            cl_com_free_hostent(&he);
         } else {
            CL_LOG_STR(CL_LOG_ERROR, "mainname in alias file is not resolvable:", main_name->c_str());
            continue;
         }
         while (hostlist->aliases().remove_alias(*main_name)) {
         }

         while (std::optional<std::string> alias = tokens.next_string()) {
            if (hostlist->aliases().add(*alias, *main_name)) {
               snprintf(printbuf, sizeof(printbuf), "\"%s\" aliased to \"%s\"", alias->c_str(), main_name->c_str());
               CL_LOG(CL_LOG_INFO, printbuf);
            } else {
               CL_LOG_STR(CL_LOG_ERROR, "alias for host exists already:", alias->c_str());
            }
         }
      }
   }
   if (fclose(fp) != 0) {
      return CL_RETVAL_CLOSE_ALIAS_FILE_FAILED;
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Re-resolve the cached hosts whose entries have expired
 *
 * The list is locked by one scoped guard while the expired entries are dropped and the entries due for a new
 * resolution are found, released while copies of the entries are resolved, and locked again while the resolved
 * copies are put back. Putting them back replaces only the entries that were copied; an entry another thread
 * added while the copies were resolved stays in the cache (CS-3347).
 *
 * @param list_p the cache
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_host_list_refresh(ocs::comm::HostList *list_p) {
   struct timeval now;

   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   gettimeofday(&now, nullptr);

   ocs::comm::HostList::Lock list_lock = list_p->lock();

   if (list_p->alias_file_changed()) {
      CL_LOG(CL_LOG_INFO, "host alias file dirty flag is set");
      cl_com_read_alias_file(list_p, list_lock);
   }

   ocs::comm::HostListConfig &config = list_p->config(list_lock);
   if (now.tv_sec == config.last_refresh_time) {
      return CL_RETVAL_OK;
   }
   config.last_refresh_time = now.tv_sec;

   // the resolve loop below runs without the lock of the list, so it must not read the list's data: another
   // thread may change the times meanwhile (CS-3357)
   const unsigned long entry_update_time = config.entry_update_time;
   const unsigned long entry_life_time = config.entry_life_time;
   const unsigned long entry_reresolve_time = config.entry_reresolve_time;

   CL_LOG(CL_LOG_INFO, "checking host entries");
   CL_LOG_INT(CL_LOG_INFO, "number of cached host entries:", static_cast<int>(list_p->size(list_lock)));

   /* max entry life time reached, remove entry */
   list_p->remove_if(list_lock, [&now, entry_life_time](const cl_com_host_spec_t &elem_host) {
      if (static_cast<time_t>(elem_host.creation_time + entry_life_time) >= now.tv_sec) {
         return false;
      }
      if (elem_host.unresolved_name != nullptr) {
         CL_LOG_STR(CL_LOG_WARNING, "entry life timeout for elem:", elem_host.unresolved_name);
      } else {
         CL_LOG(CL_LOG_WARNING, "entry life timeout for addr");
      }
      return true;
   });

   bool resolve_host = false;
   for (const ocs::comm::HostSpecPtr &elem_host : list_p->entries(list_lock)) {
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec) {
         /* max update timeout is reached, resolving entry */
         if (elem_host->unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_WARNING, "update timeout for elem:", elem_host->unresolved_name);
         } else {
            CL_LOG(CL_LOG_WARNING, "update timeout for addr");
         }
         resolve_host = true;
      }

      if (elem_host->resolve_error != CL_RETVAL_OK &&
          static_cast<time_t>(elem_host->last_resolve_time + entry_reresolve_time) < now.tv_sec) {
         /* this is only for hosts with error state */
         if (elem_host->unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_WARNING, "reresolve timeout for elem:", elem_host->unresolved_name);
         } else {
            CL_LOG(CL_LOG_WARNING, "reresolve timeout for addr");
         }
         resolve_host = true;
      }
      if (resolve_host) {
         /* we know that we have to resolve at least one host */
         break;
      }
   }
   if (!resolve_host) {
      return CL_RETVAL_OK;
   }

   /* we have to resolve at least one host in this list. Copy the entries and resolve the copies, because we don't
      want to lock the list when hosts are resolved */
   CL_LOG(CL_LOG_WARNING, "do a list copy");
   std::vector<ocs::comm::HostSpecPtr> copies = list_p->copy_entries(list_lock);
   list_lock.unlock();

   for (ocs::comm::HostSpecPtr &copy : copies) {
      cl_com_host_spec_t *elem_host = copy.get();
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec ||
          elem_host->resolve_error != CL_RETVAL_OK) {
         int resolve_error = CL_RETVAL_OK;
         cl_com_hostent_t *hostent = nullptr;

         if (elem_host->unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_INFO, "resolving host:", elem_host->unresolved_name);
            resolve_error = cl_com_gethostbyname(elem_host->unresolved_name, &hostent, nullptr);
         } else {
            CL_LOG(CL_LOG_INFO, "resolving addr");
            resolve_error = cl_com_gethostbyaddr(elem_host->in_addr, &hostent, nullptr);
         }

         /* free old entries */
         cl_com_free_hostent(&(elem_host->hostent));
         sge_free(&(elem_host->resolved_name));
         elem_host->hostent = hostent;
         elem_host->resolve_error = resolve_error;
         elem_host->last_resolve_time = now.tv_sec;
         if (elem_host->hostent != nullptr) {
            elem_host->resolved_name = strdup(elem_host->hostent->he->h_name);
            if (elem_host->resolved_name == nullptr) {
               // not put back, the cache keeps the original
               copy.reset();
               CL_LOG(CL_LOG_ERROR, "malloc() error");
               continue;
            }
            CL_LOG_STR(CL_LOG_WARNING, "host resolved as:", elem_host->resolved_name);
         }
      }
   }

   /* now we have an up-to-date copy of the original host list */
   list_lock.lock();
   list_p->merge_refreshed(list_lock, copies);
   list_lock.unlock();

   CL_LOG(CL_LOG_WARNING, "free list copy");
   return CL_RETVAL_OK;
}

/**
 * @brief Drop endpoint entries that were not used within their life time
 *
 * Runs at most once per refresh interval of the list; static entries are kept.
 *
 * @param endpoint_list the list
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without a list
 */
int cl_com_endpoint_list_refresh(ocs::comm::EndpointList *endpoint_list) {
   if (endpoint_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   struct timeval now{};
   gettimeofday(&now, nullptr);
   for (const ocs::comm::EndpointEntry &removed : endpoint_list->refresh(now.tv_sec)) {
      CL_LOG_STR(CL_LOG_INFO, "removing non static element (life timeout) with comp host:",
                 removed.comp_host.c_str());
   }
   return CL_RETVAL_OK;
}

static int cl_com_get_ip_string(struct in_addr *addr, char **ipstr) {
   char tmp_buffer[256];
   unsigned long ip, A, B, C, D;
   /*
    * This function is NOT using inet_ntoa() because on some platforms this
    * function is NOT threadsave.
    *
    * WARNING: Currently only used for error case. Might be not performant for general
    * use!
    */
   if (addr == nullptr || ipstr == nullptr) {
      CL_LOG(CL_LOG_ERROR, "one of the parameters is nullptr");
      return CL_RETVAL_PARAMS;
   }
   if (*ipstr != nullptr) {
      CL_LOG(CL_LOG_ERROR, "*ipstr must be nullptr");
      return CL_RETVAL_PARAMS;
   }

   ip = (unsigned long) ntohl(addr->s_addr);

   A = ip / (256 * 256 * 256);
   B = (ip - (A * 256 * 256 * 256)) / (256 * 256);
   C = (ip - (A * 256 * 256 * 256) - (B * 256 * 256)) / 256;
   D = ip - (A * 256 * 256 * 256) - (B * 256 * 256) - (C * 256);

   snprintf(tmp_buffer, sizeof(tmp_buffer), "%ld.%ld.%ld.%ld", A, B, C, D);
   *ipstr = strdup(tmp_buffer);
   if (*ipstr == nullptr) {
      return CL_RETVAL_MALLOC;
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Resolve an address back to a name, through the cache
 *
 * The host list is locked by one scoped guard while the cache is searched and again while a newly resolved entry
 * is appended; the name service is called without the lock (CS-3347). On an error nothing is returned in
 * @p he_copy, also when the name the address resolved to does not resolve back to it.
 *
 * @param addr the address
 * @param unique_hostname receives the canonical name; the caller frees it
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_cached_gethostbyaddr_resolve(struct in_addr *addr, char **unique_hostname,
                                               struct hostent **he_copy, int *system_error_val) {
   std::shared_ptr<ocs::comm::HostList> hostlist;
   int resolve_name_ok = 0;

   if (addr == nullptr || unique_hostname == nullptr || *unique_hostname != nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      int retval;
      cl_com_hostent_t *hostent = nullptr;

      CL_LOG(CL_LOG_WARNING, "no global hostlist, resolving without cache");
      retval = cl_com_gethostbyaddr(addr, &hostent, system_error_val);
      if (retval != CL_RETVAL_OK) {
         cl_com_free_hostent(&hostent);
         return retval;
      }
      *unique_hostname = strdup(hostent->he->h_name);
      if (he_copy != nullptr) {
         *he_copy = sge_copy_hostent(hostent->he);
      }
      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         cl_com_free_hostent(&hostent);
         return CL_RETVAL_MALLOC;
      }
      cl_com_free_hostent(&hostent);
      return CL_RETVAL_OK;
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      cl_com_host_list_refresh(hostlist.get());
   }

   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();
   if (const cl_com_host_spec_t *elem_host = hostlist->find_address(host_list_lock, *addr); elem_host != nullptr) {
      if (elem_host->resolved_name == nullptr) {
         CL_LOG(CL_LOG_INFO, "found addr in cache - not resolvable");
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_INFO,"found addr in cache, resolved name:",elem_host->resolved_name);
#endif

      *unique_hostname = strdup(elem_host->resolved_name);
      if (he_copy != nullptr && elem_host->hostent != nullptr) {
         *he_copy = sge_copy_hostent(elem_host->hostent->he);
      }
      host_list_lock.unlock();

      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   } else {
      /* resolve the host and add the host to cache */
      struct timeval now;

      int retval = CL_RETVAL_OK;
      cl_com_hostent_t *hostent = nullptr;
      char *hostname = nullptr;
      CL_LOG(CL_LOG_INFO, "addr NOT found in cache");
      host_list_lock.unlock();

      // terminates on out of memory (CS-3105)
      ocs::comm::HostSpecPtr new_spec(reinterpret_cast<cl_com_host_spec_t *>(sge_malloc(sizeof(cl_com_host_spec_t))));
      cl_com_host_spec_t *hostspec = new_spec.get();

      hostspec->unresolved_name = nullptr;
      hostspec->in_addr = (struct in_addr *) sge_malloc(sizeof(struct in_addr));
      memcpy(hostspec->in_addr, addr, sizeof(struct in_addr));

      /* resolve host with cl_com_gethostbyaddr() */
      retval = cl_com_gethostbyaddr(addr, &hostent, system_error_val);
      hostspec->hostent = hostent;
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;
      hostspec->resolved_name = nullptr;

      if (hostspec->hostent != nullptr) {
         /* CHECK for correct resolving */
         retval = cl_com_cached_gethostbyname(hostent->he->h_name, &hostname, nullptr, he_copy, nullptr);
         if (retval != CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_WARNING, "can't resolve host name", hostent->he->h_name);
            sge_free(&hostname);
            sge_free_hostent(he_copy);
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;
            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         resolve_name_ok = 1;
         if (const auto alias = hostlist->aliases().alias_of(hostent->he->h_name); alias) {
            CL_LOG_STR(CL_LOG_INFO, "resolved addr name aliased to", alias->c_str());
            if (cl_com_compare_hosts(hostname, alias->c_str()) != CL_RETVAL_OK) {
               resolve_name_ok = 0;
            }
         } else {
            if (cl_com_compare_hosts(hostname, hostent->he->h_name) != CL_RETVAL_OK &&
                strcasecmp(hostent->he->h_name, "localhost") != 0) {
               resolve_name_ok = 0;
            }
         }

         /* if names are not equal -> report error */
         if (resolve_name_ok != 1) {     /* hostname compare OK ? */

            /* create application error message */
            char error_tmp_string[1024];
            char *help = nullptr;

            cl_com_get_ip_string(addr, &help);
            snprintf(error_tmp_string, 1024, MSG_CL_TCP_FW_ADDR_NAME_RESOLVE_HOST_ERROR_SSSS,
                     help ? help : "(nullptr)",
                     hostent->he->h_name,
                     hostname,
                     hostent->he->h_name);

            if (help != nullptr) {
               sge_free(&help);
            }
            sge_free(&hostname);
            sge_free_hostent(he_copy);
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_GETHOSTADDR_ERROR, error_tmp_string);
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;

            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         /* if names are equal -> perfect ! , return resolved hostname */
         *unique_hostname = hostname;
      } else {
         /* add dummy host entry */
         host_list_lock.lock();
         hostlist->append(host_list_lock, std::move(new_spec));
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
      // a successful resolution of an address is not cached, as before
   }
#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_DEBUG,"resolved name:", *unique_hostname );
#endif
   // a failing strdup() keeps the resolved name, as before
   char *aliased_name = nullptr;
   if (const auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
      aliased_name = strdup(alias->c_str());
   }
   if (aliased_name != nullptr) {
      CL_LOG_STR(CL_LOG_DEBUG, "resolved name aliased to", aliased_name);
      sge_free(unique_hostname);
      *unique_hostname = aliased_name;
   }
   return CL_RETVAL_OK;
}

/** @brief Resolve an address, through the cache, with the name format as fallback
 *
 * Resolves an address, and only if that does not work builds a name from the format.
 *
 * The format cannot be tried first here. In the other direction a name can be held
 * against the format and either fits it or does not, but every address fits: nothing
 * about 192.168.125.22 says whether it belongs to a host the name service knows or to
 * a client named after its address. Building a name for every address would rename
 * every host in the cluster and none of them would match what they announce.
 *
 * As a fallback it is unambiguous. An address the name service can resolve keeps the
 * name it has; only an address nothing knows about is given the name the format makes
 * of it, which is exactly the case the format exists for.
 *
 * @param addr the address to resolve
 * @param unique_hostname receives the canonical name; the caller frees it
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cached_gethostbyaddr(struct in_addr *addr, char **unique_hostname, struct hostent **he_copy,
                                int *system_error_val) {
   int ret = cl_com_cached_gethostbyaddr_resolve(addr, unique_hostname, he_copy, system_error_val);
   if (ret == CL_RETVAL_OK) {
      return ret;
   }

   const char *format = cl_commlib_get_address_from_hostname();
   if (format == nullptr) {
      return ret;
   }

   /* the step above reports a failure, whatever it may have allocated goes first */
   if (unique_hostname != nullptr && *unique_hostname != nullptr) {
      sge_free(unique_hostname);
   }
   if (he_copy != nullptr && *he_copy != nullptr) {
      sge_free_hostent(he_copy);
   }

   char *built_name = cl_com_hostname_from_address(addr, format);
   if (built_name == nullptr) {
      return ret;
   }

   CL_LOG_STR(CL_LOG_INFO, "address does not resolve, name built from it:", built_name);
   *unique_hostname = built_name;

   if (he_copy != nullptr) {
      *he_copy = cl_com_make_hostent(built_name, addr);
      if (*he_copy == nullptr) {
         sge_free(unique_hostname);
         return CL_RETVAL_MALLOC;
      }
   }

   return CL_RETVAL_OK;
}


#if CL_DO_COMMUNICATION_DEBUG
int cl_com_print_host_info(cl_com_hostent_t *hostent_p ) {

   char** tp = nullptr;
   struct in_addr in;

   if (hostent_p == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }
   if (hostent_p->he == nullptr ) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }
   if (hostent_p->he->h_addr == nullptr ||
       hostent_p->he->h_name == nullptr ||
       hostent_p->he->h_aliases == nullptr ||
       hostent_p->he->h_addr_list == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   memcpy(&in.s_addr,hostent_p->he->h_addr,sizeof (in.s_addr));
   CL_LOG_STR( CL_LOG_INFO, "official name of host : ", hostent_p->he->h_name );
   for (tp = hostent_p->he->h_aliases; *tp; tp++) {
      CL_LOG_STR( CL_LOG_INFO, "alias                 : ", *tp );
   }
   return CL_RETVAL_OK;
}
#endif

/**
 * @brief Setup service
 *
 * This function is used to setup a connection service handler. All service
 * specific setup is done here. When the setup was done the connection can
 * be used to call cl_com_connection_request_handler(). To shutdown the
 * service a call to cl_com_connection_request_handler_cleanup() must be done.
 * This function is only a wrapper for the correct
 * cl_com_xxx_connection_request_handler_setup() function of the selected
 * framework.
 *
 * @param connection pointer to a inizialized connection
 * @param local_endpoint the endpoint to listen as
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_connection_request_handler_cleanup, #cl_com_connection_request_handler
 */
int cl_com_connection_request_handler_setup(cl_com_connection_t *connection, cl_com_endpoint_t *local_endpoint) {
   int retval = CL_RETVAL_OK;
   bool only_prepare_service = false;
   if (connection != nullptr) {
      if (connection->local != nullptr ||
          connection->remote != nullptr) {
         CL_LOG(CL_LOG_ERROR, "no free connection");
         return CL_RETVAL_PARAMS;
      }
      /* create local endpoint */
      connection->local = cl_com_dup_endpoint(local_endpoint);
      if (connection->local == nullptr) {
         return CL_RETVAL_MALLOC;
      }
      /* set service handler flag */
      connection->service_handler_flag = CL_COM_SERVICE_HANDLER;

      retval = CL_RETVAL_UNKNOWN;
      only_prepare_service = cl_commlib_get_global_param(CL_COMMLIB_DELAYED_LISTEN);
      switch (connection->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            retval = cl_com_tcp_connection_request_handler_setup(connection, only_prepare_service);
            break;
         }
         case CL_CT_UNDEFINED: {
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
      if (retval != CL_RETVAL_OK) {
         /* free endpoint */
         cl_com_free_endpoint(&(connection->local));
         /* reset service handler flag */
         connection->service_handler_flag = CL_COM_SERVICE_UNDEFINED;
      }
      return retval;
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}


/**
 * @brief Get new incomming connections
 *
 * This wrapper function will call the correct
 * cl_com_xxx_connection_request_handler() function for the selected
 * framework.
 * It will create a new connection pointer and sets new_connection to the
 * new connection when connection requests are queueing. new_connection
 * must point to nullptr when calling this function.
 * The new connection must be handled (and erased) by the caller of this
 * function.
 *
 * @param connection pointer to service connection struct. (Created with a call to cl_com_connection_request_handler_setup())
 * @param new_connection pointer to an address of a cl_com_connection_t struct. (will be set to a new connection)
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_connection_request_handler_cleanup, #cl_com_connection_request_handler_setup, #cl_com_connection_request_handler
 */
int cl_com_connection_request_handler(cl_com_connection_t *connection, cl_com_connection_t **new_connection) {
   int retval = CL_RETVAL_OK;

   if (connection != nullptr) {
      if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
         CL_LOG(CL_LOG_ERROR, "connection service handler flag not set");
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }
      switch (connection->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            retval = cl_com_tcp_connection_request_handler(connection, new_connection);
            break;
         }
         case CL_CT_UNDEFINED: {
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
      connection->data_read_flag = CL_COM_DATA_NOT_READY;
      if (*new_connection != nullptr && retval == CL_RETVAL_OK) {
         /* setup new cl_com_connection_t */
         switch (connection->framework_type) {
            case CL_CT_TCP:
            case CL_CT_SSL_TLS: {
               if (cl_com_tcp_uses_tls(*new_connection)) {
                  // the TLS handshake comes first, see cl_com_tcp_connection_complete_accept()
                  (*new_connection)->connection_state = CL_ACCEPTING;
                  (*new_connection)->connection_sub_state = CL_COM_ACCEPT_INIT;
               } else {
                  (*new_connection)->connection_state = CL_CONNECTING;
                  (*new_connection)->connection_sub_state = CL_COM_READ_INIT;
               }
               break;
            }
            case CL_CT_UNDEFINED: {
               break;
            }
         }
         (*new_connection)->service_handler_flag = CL_COM_CONNECTION;
         (*new_connection)->was_accepted = true;
         (*new_connection)->local = cl_com_dup_endpoint(connection->local);

         if ((*new_connection)->local == nullptr) {
            cl_com_close_connection(new_connection);
            retval = CL_RETVAL_MALLOC;
         }
      }

      return retval;
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;

}

/**
 * @brief Cleanup service
 *
 * This wrapper function calls the correct
 * cl_com_xxx_connection_request_handler_cleanup() function to shutdown a
 * server connection.
 *
 * @param connection open service connection struct
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_connection_request_handler, #cl_com_connection_request_handler_setup
 */
int cl_com_connection_request_handler_cleanup(cl_com_connection_t *connection) { /* CR check */
   if (connection != nullptr) {

      if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }
      switch (connection->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            return cl_com_tcp_connection_request_handler_cleanup(connection);
         }
         case CL_CT_UNDEFINED: {
            break;
         }
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}



/**
 * @brief Check for incomming data
 *
 * This function is a wrapper for the correct
 * cl_com_xxx_open_connection_request_handler() function of the selected
 * framework.
 * This function will set the connection data_read_flag if there is any
 * data to read from this connection.
 *
 * @param poll_handle the `poll()` arrays, reused between calls
 * @param handle the handle whose connections are checked
 * @param timeout_val_sec how long to wait, seconds
 * @param timeout_val_usec how long to wait, microseconds
 * @param select_mode whether to watch for reading, writing or both
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @warning The handle's connection list must be locked by the caller.
 *
 * @see `cl_com_tcp_open_connection_request_handler()`
 */
int cl_com_open_connection_request_handler(cl_com_poll_t *poll_handle, cl_com_handle_t *handle, int timeout_val_sec,
                                           int timeout_val_usec, cl_select_method_t select_mode) {
   cl_com_connection_t *service_connection = nullptr;
   int usec_rest = timeout_val_usec;
   int sec_param = timeout_val_sec;

   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   service_connection = handle->service_handler;

   /* as long as global CL_COMMLIB_DELAYED_LISTEN is enabled we don't want to
      do a select on the service connection */
   if (cl_commlib_get_global_param(CL_COMMLIB_DELAYED_LISTEN)) {
      service_connection = nullptr;
   } else {
      /* for read select calls we have to check if max. conneciton count is reached or
         handle is going down ... */
      if (select_mode == CL_RW_SELECT || select_mode == CL_R_SELECT) {
         if (handle->do_shutdown != 0 || handle->max_connection_count_reached) {
            service_connection = nullptr;
         }
      }
   }

   /* service_handler flag must be reseted in any case */
   if (service_connection == nullptr && handle->service_handler != nullptr) {
      handle->service_handler->data_read_flag = CL_COM_DATA_NOT_READY;
   }

   if (timeout_val_usec >= 1000000) {
      int full_usec_seconds = 0;

      usec_rest = timeout_val_usec % 1000000;           /* usec parameter for select should not be > 1000000 !!!*/
      full_usec_seconds = timeout_val_usec / 1000000;   /* full seconds from timeout_val_usec parameter */
      sec_param = timeout_val_sec +
                  full_usec_seconds;  /* add full seconds from usec parameter to timeout_val_sec parameter */
   }

   if (handle->connection_list != nullptr) {
      switch (handle->framework) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            return cl_com_tcp_open_connection_request_handler(poll_handle, handle, *handle->connection_list,
                                                              service_connection,
                                                              sec_param, usec_rest, select_mode);
         }
         case CL_CT_UNDEFINED: {
            break;
         }
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }

   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Release the `poll()` arrays
 * @param poll_handle the arrays
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_poll_array(cl_com_poll_t *poll_handle) {
   /*
    * This procedure releases the memory malloc()ed inside
    * the specified cl_com_poll_t structure.
    */
   if (poll_handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (poll_handle->poll_array != nullptr) {
      sge_free(&(poll_handle->poll_array));
   }
   if (poll_handle->poll_con != nullptr) {
      sge_free(&(poll_handle->poll_con));
   }
   poll_handle->poll_array = nullptr;
   poll_handle->poll_con = nullptr;
   poll_handle->poll_fd_count = 0;
   CL_LOG(CL_LOG_INFO, "Freed poll_handle");
   return CL_RETVAL_OK;
}

/** @brief Grow the `poll()` arrays to hold this many connections
 * @param poll_handle the arrays
 * @param nr_of_malloced_connections how many entries are needed
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_malloc_poll_array(cl_com_poll_t *poll_handle, unsigned long nr_of_malloced_connections) {

   /*
    * Free and re-malloc() the buffers of the specified poll_handle to the
    * so that nr_of_malloced_connections fit into the buffers.
    */
   if (poll_handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   cl_com_free_poll_array(poll_handle);

   poll_handle->poll_array = (struct pollfd *) sge_malloc(nr_of_malloced_connections * sizeof(struct pollfd));
   if (poll_handle->poll_array == nullptr) {
      cl_com_free_poll_array(poll_handle);
      return CL_RETVAL_MALLOC;
   }

   poll_handle->poll_con = (cl_com_connection_t **) sge_malloc(
           nr_of_malloced_connections * sizeof(cl_com_connection_t *));
   if (poll_handle->poll_con == nullptr) {
      cl_com_free_poll_array(poll_handle);
      return CL_RETVAL_MALLOC;
   }

   poll_handle->poll_fd_count = nr_of_malloced_connections;
   CL_LOG_INT(CL_LOG_INFO, "nr of file descriptors fitting into the poll_array: ", (int) poll_handle->poll_fd_count);
   return CL_RETVAL_OK;
}

/** @brief Carry an accepted connection through its connect handshake
 *
 * Follows #cl_com_connection_complete_accept: reads the GMSH and the CM of the client, resolves and checks the
 * client's endpoint, enters a unique endpoint into the index of the connection list and sends the CRM.
 * With a timeout of 0 the function returns after one read try, and the caller calls it again. The caller holds
 * the lock of the connection list.
 *
 * @param connection_list the handle's connections
 * @param connection_list_lock the caller's guard of @p connection_list, which holds it
 * @param connection the connection being completed, a member of @p connection_list
 * @param timeout when to give up
 * @param select_mode what the connection was polled for
 * @return #CL_RETVAL_OK when the connection is connected, #CL_RETVAL_UNCOMPLETE_READ while waiting for client data,
 *         #CL_RETVAL_UNCOMPLETE_WRITE when not all data could be sent, #CL_RETVAL_MALLOC if the copy of the connect
 *         message for the debug clients cannot be allocated (the caller closes the connection), else a `CL_RETVAL_*`
 *         code
 */
int cl_com_connection_complete_request(ocs::comm::ConnectionList &connection_list,
                                       const ocs::comm::ConnectionList::Lock &connection_list_lock,
                                       cl_com_connection_t *connection, long timeout, cl_select_method_t select_mode) {
   struct timeval now;
   int retval = CL_RETVAL_OK;
   cl_com_CM_t *cm_message = nullptr;
   cl_com_CRM_t *crm_message = nullptr;
   char *unique_host = nullptr;
   struct in_addr tmp_addr;
   int do_read_select = 0;
   int do_write_select = 0;
   char tmp_buffer[MAX_STRING_SIZE];

   unsigned long data_read = 0;
   unsigned long data_to_read;
   unsigned long data_written = 0;
   int connect_port = -1;


   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection");
      return CL_RETVAL_PARAMS;
   }
   if (connection->connection_state != CL_CONNECTING) {
      CL_LOG(CL_LOG_ERROR, "connection state is not connecting");
      return CL_RETVAL_ALLREADY_CONNECTED;
   }

   // A previous SSL_write might have reported SSL_ERROR_WANT_WRITE or SSL_ERROR_WANT_READ.
   // In this case we have to repeate the SSL_write call, even if the socket is ready to read.
#if defined(OCS_WITH_OPENSSL)
   if (cl_com_tcp_write_repeat_required(connection)) {
      // need to repeat an earlier write operation
      select_mode = CL_W_SELECT;
   }
#endif

   switch (select_mode) {
      case CL_RW_SELECT:
         do_read_select = 1;
         do_write_select = 1;
         break;
      case CL_R_SELECT:
         do_read_select = 1;
         break;
      case CL_W_SELECT:
         do_write_select = 1;
         break;
   }

   if (do_read_select) {
      if (connection->connection_sub_state == CL_COM_READ_INIT) {
         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_READ_INIT");
         if (connection->remote != nullptr) {
            CL_LOG(CL_LOG_ERROR, "connection is not free");
            return CL_RETVAL_PARAMS;
         }
         /* set connecting timeout in private structure */
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + timeout;
         connection->read_gmsh_header->dl = 0;
         connection->data_read_buffer_pos = 0;
         connection->data_read_buffer_processed = 0;
         connection->connection_sub_state = CL_COM_READ_GMSH;
         connection->data_write_flag = CL_COM_DATA_NOT_READY;
      }

      if (connection->connection_sub_state == CL_COM_READ_GMSH) {
         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_READ_GMSH");

         /* read in GMSH header (General Message Size Header)*/
         data_read = 0;
         retval = cl_com_read_GMSH(connection, &data_read);

         if (retval != CL_RETVAL_OK) {
            return retval;
         }
         connection->connection_sub_state = CL_COM_READ_CM;
      }

      if (connection->connection_sub_state == CL_COM_READ_CM) {
         ocs::ByteBuffer tmp_connect_message_buffer;   // a copy of the CM for the debug clients
         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_READ_CM");

         /* calculate (rest) data size to read = data length - stream buff position */

         data_to_read = connection->read_gmsh_header->dl -
                        (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
#if CL_DO_COMMUNICATION_DEBUG
         CL_LOG_INT(CL_LOG_INFO,"data to read=",(int)data_to_read);
#endif

         if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            CL_LOG(CL_LOG_ERROR, "stream buffer to small");
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         /* is data already in buffer ? */
         if (data_to_read > 0) {
            data_read = 0;
            retval = cl_com_read(connection,
                                 &(connection->data_read_buffer[(connection->data_read_buffer_pos)]), /* position to continue */
                                 data_to_read,
                                 &data_read);               /* returns the data bytes read */
            connection->data_read_buffer_pos =
                    connection->data_read_buffer_pos + data_read; /* add data read count to buff position */

            if (retval != CL_RETVAL_OK) {
               return retval;
            }
         }

         /*
          * Since xml parsing will destroy specified buffer (putting string termination chars into)
          * we have to make a copy of the buffer if debug clients are connected.
          */
         if (connection->handler != nullptr) {
            switch (connection->handler->debug_client_setup->dc_mode) {
               /* don't add default case for this switch! */
               case CL_DEBUG_CLIENT_ALL:
               case CL_DEBUG_CLIENT_MSG: {
                  // the peer chose the size: out of memory closes this connection, it does not end the daemon
                  const std::size_t cm_size = connection->read_gmsh_header->dl;
                  if (ocs_cl_com_resize_peer_sized(tmp_connect_message_buffer, cm_size) != CL_RETVAL_OK) {
                     return CL_RETVAL_MALLOC;
                  }
                  if (cm_size > 0) {
                     memcpy(tmp_connect_message_buffer.data(),
                            &connection->data_read_buffer[connection->data_read_buffer_processed], cm_size);
                  }
                  break;
               }
               case CL_DEBUG_CLIENT_OFF:
               case CL_DEBUG_CLIENT_APP: {
                  break;
               }
            }
         }

         retval = cl_xml_parse_CM(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                                  connection->read_gmsh_header->dl, &cm_message);
         if (retval != CL_RETVAL_OK) {
            cl_com_free_cm_message(&cm_message);
            return retval;
         }

         connection->data_read_buffer_processed =
                 connection->data_read_buffer_processed + connection->read_gmsh_header->dl;

         /* resolve hostnames */
         connection->crm_state = CL_CRM_CS_UNDEFINED;

         if ((retval = cl_com_cached_gethostbyname(cm_message->dst->comp_host, &unique_host, &tmp_addr, nullptr, nullptr)) !=
             CL_RETVAL_OK) {
            if (cm_message->dst->comp_host != nullptr) {
               snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_CANT_RESOLVE_DESTINATION_HOST_S,
                        cm_message->dst->comp_host);
            } else {
               snprintf(tmp_buffer, sizeof(tmp_buffer), SFNMAX, MSG_CL_TCP_FW_EMPTY_DESTINATION_HOST);
            }
            cl_commlib_push_application_error(CL_LOG_ERROR, retval, tmp_buffer);
            unique_host = strdup("(HOST_NOT_RESOLVABLE)");
         }

         if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
             cl_com_compare_hosts(cm_message->dst->comp_host, unique_host) != CL_RETVAL_OK) {
            int string_size = 1;

            CL_LOG(CL_LOG_ERROR, "hostname resolve error (destination):");
            CL_LOG_STR(CL_LOG_ERROR, "remote host name from connect message:", cm_message->dst->comp_host);
            CL_LOG_STR(CL_LOG_ERROR, "local resolving of remote host name  :", unique_host);

            if (cm_message->dst->comp_host != nullptr && unique_host != nullptr) {
               snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_REMOTE_DESTINATION_HOSTNAME_X_NOT_Y_SS,
                        cm_message->dst->comp_host, unique_host);
            } else {
               snprintf(tmp_buffer, sizeof(tmp_buffer), SFNMAX, MSG_CL_TCP_FW_EMPTY_DESTINATION_HOST);
            }
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, tmp_buffer);


            /* deny access to connected client */
            connection->crm_state = CL_CRM_CS_DENIED;

            /* overwrite and free last error */
            if (connection->crm_state_error != nullptr) {
               sge_free(&(connection->crm_state_error));
            }

            /* calculate string size */
            string_size += strlen(MSG_CL_CRM_ERROR_MESSAGE2_SS);
            if (cm_message->dst->comp_host != nullptr) {
               string_size += strlen(cm_message->dst->comp_host);
            }
            if (unique_host != nullptr) {
               string_size += strlen(unique_host);
            }

            /* malloc error message text (destroyed when connection is deleted) */
            connection->crm_state_error = sge_malloc(sizeof(char) * string_size);

            /* copy error message into connection->crm_state_error */
            if (connection->crm_state_error != nullptr) {
               if (cm_message->dst->comp_host != nullptr && unique_host != nullptr) {
                  snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE2_SS,
                           cm_message->dst->comp_host, unique_host);
               } else {
                  snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE2_SS, "", "");
               }
            }
         }
         connection->client_dst = cl_com_create_endpoint(unique_host, cm_message->dst->comp_name,
                                                         cm_message->dst->comp_id, &tmp_addr);
         sge_free(&unique_host);

         if (cm_message->rdata != nullptr) {
            if ((retval = cl_com_cached_gethostbyname(cm_message->rdata->comp_host, &unique_host, &tmp_addr, nullptr,
                                                      nullptr)) != CL_RETVAL_OK) {
               if (cm_message->rdata->comp_host != nullptr) {
                  snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_CANT_RESOLVE_RDATA_HOST_S,
                           cm_message->rdata->comp_host);
               } else {
                  snprintf(tmp_buffer, sizeof(tmp_buffer), SFNMAX, MSG_CL_TCP_FW_EMPTY_RDATA_HOST);
               }
               cl_commlib_push_application_error(CL_LOG_ERROR, retval, tmp_buffer);
               unique_host = strdup("(HOST_NOT_RESOLVABLE)");
            }
            connection->remote = cl_com_create_endpoint(unique_host,
                                                        cm_message->rdata->comp_name,
                                                        cm_message->rdata->comp_id,
                                                        &tmp_addr);

            if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
                cl_com_compare_hosts(cm_message->rdata->comp_host, unique_host) != CL_RETVAL_OK) {
               int string_size = 1;

               CL_LOG(CL_LOG_ERROR, "hostname resolve error (rdata):");
               CL_LOG_STR(CL_LOG_ERROR, "remote host name from connect message:", cm_message->rdata->comp_host);
               CL_LOG_STR(CL_LOG_ERROR, "local resolving of remote host name  :", unique_host);

               if (cm_message->rdata->comp_host != nullptr && unique_host != nullptr) {
                  snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_REMOTE_RDATA_HOSTNAME_X_NOT_Y_SS,
                           cm_message->rdata->comp_host, unique_host);
               } else {
                  snprintf(tmp_buffer, sizeof(tmp_buffer), SFNMAX, MSG_CL_TCP_FW_EMPTY_RDATA_HOST);
               }
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, tmp_buffer);


               /* deny access to connected client */
               connection->crm_state = CL_CRM_CS_DENIED;

               /* overwrite and free last error */
               if (connection->crm_state_error != nullptr) {
                  sge_free(&(connection->crm_state_error));
               }

               /* calculate string size */
               string_size += strlen(MSG_CL_CRM_ERROR_MESSAGE3_SS);
               if (cm_message->rdata->comp_host != nullptr) {
                  string_size += strlen(cm_message->rdata->comp_host);
               }
               if (unique_host != nullptr) {
                  string_size += strlen(unique_host);
               }

               /* malloc error message text (destroyed when connection is deleted) */
               connection->crm_state_error = sge_malloc(sizeof(char) * string_size);

               /* copy error message into connection->crm_state_error */
               if (connection->crm_state_error != nullptr) {
                  if (cm_message->rdata->comp_host != nullptr && unique_host != nullptr) {
                     snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE3_SS,
                              cm_message->rdata->comp_host, unique_host);
                  } else {
                     snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE3_SS, "", "");
                  }
               }
            }
            sge_free(&unique_host);
         }

         connection->data_flow_type = cm_message->ct;
         connection->data_format_type = cm_message->df;
         connection->auto_close_type = cm_message->ac;
         switch (connection->auto_close_type) {
            case CL_CM_AC_ENABLED:
               CL_LOG(CL_LOG_INFO, "client's auto close mode is enabled");
               break;
            case CL_CM_AC_DISABLED:
               CL_LOG(CL_LOG_INFO, "client's auto close mode is disabled");
               break;
            default:
               CL_LOG(CL_LOG_ERROR, "unexpeced auto close mode request from client");
         }

         if (connection->data_read_buffer_pos != connection->data_read_buffer_processed) {
            unsigned long unexpected = connection->data_read_buffer_pos - connection->data_read_buffer_processed;
            CL_LOG_INT(CL_LOG_ERROR, "recevied more or less than expected:", (int) unexpected);
         }

         if (connection->remote == nullptr) {
            cl_com_free_endpoint(&(connection->client_dst));
            cl_com_free_cm_message(&cm_message);
            return CL_RETVAL_MALLOC;
         }

         if (connection->client_dst == nullptr) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            return CL_RETVAL_MALLOC;
         }

         if ((retval = cl_com_connection_get_connect_port(connection, &connect_port)) != CL_RETVAL_OK) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            return retval;
         }
         if (connect_port != 0) {
            CL_LOG(CL_LOG_ERROR, "unexpected error: connect port should be still 0 here");
         } else if ((retval = cl_com_connection_set_connect_port(connection, (int) cm_message->port)) != CL_RETVAL_OK) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            return retval;
         }

         if (connection->handler != nullptr) {
            switch (connection->handler->debug_client_setup->dc_mode) {
               /* don't add default case for this switch! */
               case CL_DEBUG_CLIENT_ALL:
               case CL_DEBUG_CLIENT_MSG: {
                  cl_com_message_t *dummy_message = nullptr;
                  cl_com_create_message(&dummy_message);
                  if (dummy_message != nullptr) {
                     dummy_message->message_df = CL_MIH_DF_CM;
                     dummy_message->message_mat = CL_MIH_MAT_NAK;
                     gettimeofday(&dummy_message->message_receive_time, nullptr);
                     gettimeofday(&dummy_message->message_remove_time, nullptr);
                     dummy_message->message_length = tmp_connect_message_buffer.size();
                     dummy_message->payload = std::move(tmp_connect_message_buffer);
                     cl_com_add_debug_message(connection, nullptr, dummy_message);
                     cl_com_free_message(&dummy_message);
                  }
                  break;
               }
               case CL_DEBUG_CLIENT_OFF:
               case CL_DEBUG_CLIENT_APP: {
                  break;
               }
            }
         }

         cl_com_free_cm_message(&cm_message);

         /* Check if remote connection matches resolved client host name.
          *
          * trust_client_hostname takes the name the client announced and asks nothing
          * further of it. What is given up is this check and only this check: the
          * name is no longer held against the host the connection address resolves
          * to. Where a client reaches the master through address translation the two
          * can never agree - the address belongs to whatever forwarded the
          * connection, the name to the client behind it.
          *
          * The rdata check further up is a different question and stays as it is. It
          * asks whether the announced name resolves to itself, which says nothing
          * about where the connection came from. */
         if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
             !cl_commlib_get_global_param(CL_COMMLIB_TRUST_CLIENT_HOSTNAME) &&
             cl_com_compare_hosts(connection->remote->comp_host, connection->client_host_name) != CL_RETVAL_OK) {
            int string_size = 1;
            CL_LOG(CL_LOG_ERROR, "hostname address resolving error (IP based)");
            CL_LOG_STR(CL_LOG_ERROR, "hostname from address resolving:", connection->client_host_name);
            CL_LOG_STR(CL_LOG_ERROR, "resolved hostname from client:", connection->remote->comp_host);

            if (connection->client_host_name != nullptr && connection->remote->comp_host != nullptr) {
               DSTRING_STATIC(dstr, INET_ADDRSTRLEN);
               snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_IP_ADDRESS_RESOLVING_X_NOT_Y_SSS,
                        connection->client_host_name, cl_com_connection_get_ip(connection, &dstr), connection->remote->comp_host);
            } else {
               if (connection->client_host_name == nullptr) {
                  DSTRING_STATIC(dstr, INET_ADDRSTRLEN);
                  snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_CANT_RESOLVE_CLIENT_IP_S,
                     cl_com_connection_get_ip(connection, &dstr));
               } else {
                  snprintf(tmp_buffer, sizeof(tmp_buffer), SFNMAX, MSG_CL_TCP_FW_EMPTY_REMOTE_HOST);
               }
            }
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, tmp_buffer);


            /* deny access to connected client */
            connection->crm_state = CL_CRM_CS_DENIED;

            /* overwrite and free last error */
            if (connection->crm_state_error != nullptr) {
               sge_free(&(connection->crm_state_error));
               connection->crm_state_error = nullptr;
            }

            /* calculate string size */
            string_size += strlen(MSG_CL_CRM_ERROR_MESSAGE4_SSS);
            string_size += INET_ADDRSTRLEN;
            if (connection->remote->comp_host != nullptr) {
               string_size += strlen(connection->remote->comp_host);
            }
            if (connection->client_host_name != nullptr) {
               string_size += strlen(connection->client_host_name);
            }

            /* malloc error message text (destroyed when connection is deleted) */
            connection->crm_state_error = sge_malloc(sizeof(char) * string_size);

            /* copy error message into connection->crm_state_error */
            if (connection->crm_state_error != nullptr) {
               DSTRING_STATIC(dstr, INET_ADDRSTRLEN);
               if (connection->client_host_name != nullptr && connection->remote->comp_host != nullptr) {
                  snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                           cl_com_connection_get_ip(connection, &dstr),
                           connection->client_host_name, connection->remote->comp_host);
               } else {
                  snprintf(connection->crm_state_error, string_size, MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                           cl_com_connection_get_ip(connection, &dstr), "", "");
               }
            }
         }

         if (connection->remote->comp_id == 0) {
            cl_com_handle_t *handle = connection->handler;

            /* connection list should be locked in higher framework */
            if (handle != nullptr) {
               unsigned long counter = 0;

               /************************************
               * search unique client id           *
               ************************************/
               /* connection list is locked by calling function , so we do not need to lock the connection list */
               connection->remote->comp_id = handle->next_free_client_id;
               sge_free(&(connection->remote->hash_id));
               connection->remote->hash_id = cl_create_endpoint_string(connection->remote);
               if (connection->remote->hash_id == nullptr) {
                  return CL_RETVAL_MALLOC;
               }
               while (connection_list.find(connection_list_lock, connection->remote) != nullptr) {

                  /* break in case of to many connections */
                  if (counter > CL_DEFINE_MAX_MESSAGE_ID) {
                     break;
                  }

                  /* this id is not unique, increment client id */
                  if (handle->next_free_client_id >= CL_DEFINE_MAX_MESSAGE_ID) {
                     handle->next_free_client_id = 1;
                  } else {
                     handle->next_free_client_id++;
                  }
                  connection->remote->comp_id = handle->next_free_client_id;
                  sge_free(&(connection->remote->hash_id));
                  connection->remote->hash_id = cl_create_endpoint_string(connection->remote);
                  if (connection->remote->hash_id == nullptr) {
                     return CL_RETVAL_MALLOC;
                  }
                  counter++;
               }
               CL_LOG_INT(CL_LOG_INFO, "client got auto client id:", (int) connection->remote->comp_id);

               /* always increment client id */
               if (handle->next_free_client_id >= CL_DEFINE_MAX_MESSAGE_ID) {
                  handle->next_free_client_id = 1;
               } else {
                  handle->next_free_client_id = handle->next_free_client_id + 1;
               }
            } else {
               CL_LOG(CL_LOG_WARNING, "handle of connection is not set");
               if (connection->remote->comp_id == 0) {
                  connection->remote->comp_id = 1;
               }
            }
         }
         connection->read_buffer_timeout_time = 0;
         connection->statistic->real_bytes_received += connection->data_read_buffer_processed;
         connection->connection_sub_state = CL_COM_READ_INIT_CRM;
      }

      if (connection->connection_sub_state == CL_COM_READ_INIT_CRM) {
         char *params = nullptr;
         const char *connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK;
         const char *connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK;
         unsigned long connect_response_message_size = 0;
         unsigned long gmsh_message_size = 0;

         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_READ_INIT_CRM");

         if (connection->crm_state == CL_CRM_CS_DENIED) {
            if (connection->crm_state_error == nullptr) {
               connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_HOSTNAME_RESOLVING_ERROR;
            } else {
               connection_status_text = connection->crm_state_error;
            }
            connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;
            CL_LOG(CL_LOG_ERROR, connection_status_text);
         }

         if (connection->crm_state == CL_CRM_CS_UNDEFINED) {
            connection->crm_state = CL_CRM_CS_CONNECTED;  /* if is ok, this is ok */

            if (strcmp(connection->local->comp_name, connection->client_dst->comp_name) != 0 ||
                connection->local->comp_id != connection->client_dst->comp_id) {

               snprintf(tmp_buffer, sizeof(tmp_buffer),
                        MSG_CL_TCP_FW_ENDPOINT_X_DOESNT_MATCH_Y_SSUSSU,
                        connection->local->comp_host,
                        connection->local->comp_name,
                        static_cast<uint32_t>(connection->local->comp_id),
                        connection->client_dst->comp_host,
                        connection->client_dst->comp_name,
                        static_cast<uint32_t>(connection->client_dst->comp_id));

               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, tmp_buffer);

               connection->crm_state = CL_CRM_CS_DENIED;
               connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

               /* overwrite and free last error */
               if (connection->crm_state_error != nullptr) {
                  sge_free(&(connection->crm_state_error));
               }

               connection->crm_state_error = strdup(tmp_buffer);
               if (connection->crm_state_error == nullptr) {
                  connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_COMPONENT_NOT_FOUND;
               } else {
                  connection_status_text = connection->crm_state_error;
               }
            }
         }

         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            cl_com_handle_t *handler = connection->handler;
            if (handler != nullptr) {
               /************************************
               * check duplicate endpoint entries  *
               ************************************/
               /* connection list is locked by calling function , so we do not need to lock the connection list */
               if (cl_com_connection_t *tmp_con = connection_list.find(connection_list_lock, connection->remote);
                   tmp_con != nullptr) {
                  /* endpoint is not unique, check already connected endpoint */
                  tmp_con->check_endpoint_flag = true;
                  /*
                   * delete the hash_id of the connection, otherwise the
                   * current one would not have a hash key anymore
                   */
                  if (connection->remote != nullptr && connection->remote->hash_id != nullptr) {
                     sge_free(&(connection->remote->hash_id));
                  }
                  snprintf(tmp_buffer, sizeof(tmp_buffer),
                           MSG_CL_TCP_FW_ENDPOINT_X_ALREADY_CONNECTED_SSU,
                           connection->remote->comp_host,
                           connection->remote->comp_name,
                           static_cast<uint32_t>(connection->remote->comp_id));

                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, tmp_buffer);

                  connection->crm_state = CL_CRM_CS_ENDPOINT_NOT_UNIQUE; /* CL_CRM_CS_DENIED; */
                  connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_UNIQUE;

                  /* overwrite and free last error             */
                  if (connection->crm_state_error != nullptr) {
                     sge_free(&(connection->crm_state_error));
                  }

                  connection->crm_state_error = strdup(tmp_buffer);

                  if (connection->crm_state_error == nullptr) {
                     connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_ENDPOINT_NOT_UNIQUE_ERROR;
                  } else {
                     connection_status_text = connection->crm_state_error;
                  }
                  CL_LOG(CL_LOG_ERROR, connection_status_text);
               } else {
                  CL_LOG(CL_LOG_INFO, "new client is unique, add it to the index");

                  /*
                   * Incoming (accepted) connections are indexed when the client endpoint name is
                   * resolved. Here the client is unique and its endpoint has a key. The lookup above
                   * ran under the same list lock, so the index cannot meet another connection's entry;
                   * if it did, it logs, leaves that entry and refuses this client (CS-3347).
                   */
                  if (!connection_list.index(connection_list_lock, connection)) {
                     connection->crm_state = CL_CRM_CS_ENDPOINT_NOT_UNIQUE;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_UNIQUE;
                     connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_ENDPOINT_NOT_UNIQUE_ERROR;
                  }
               }
            } else {
               CL_LOG(CL_LOG_WARNING, "connection list has no handler");
            }
         }

         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            /*************************************
            * check new debug client             *
            *************************************/
            if (connection->data_flow_type == CL_CM_CT_STREAM) {
               CL_LOG(CL_LOG_ERROR, "new STREAM connection");
               if (strcmp(connection->remote->comp_name, CL_COM_DEBUG_CLIENT_NAME) == 0) {
                  int in_port = 0;
                  int ret = 0;
                  bool client_ok = true;
                  if ((ret = cl_com_connection_get_client_socket_in_port(connection, &in_port)) != CL_RETVAL_OK) {
                     CL_LOG_STR(CL_LOG_ERROR, "could not get client in socket connect port:", cl_get_error_text(ret));
                  }
                  CL_LOG_INT(CL_LOG_INFO, "new debug client connection from port", in_port);

                  /* check debug client reserved port */
                  if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
                     CL_LOG(CL_LOG_ERROR, "new debug client connection is not from a reserved port");
                     client_ok = false;
                     snprintf(tmp_buffer, sizeof(tmp_buffer),
                              MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                              connection->remote->comp_host,
                              connection->remote->comp_name,
                              static_cast<uint32_t>(connection->remote->comp_id));

                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION, tmp_buffer);

                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

                     /* overwrite and free last error */
                     if (connection->crm_state_error != nullptr) {
                        sge_free(&(connection->crm_state_error));
                     }

                     connection->crm_state_error = strdup(tmp_buffer);

                     if (connection->crm_state_error == nullptr) {
                        connection_status_text = MSG_CL_TCP_FW_RESERVED_PORT_CONNECT_ERROR;
                     } else {
                        connection_status_text = connection->crm_state_error;
                     }
                     CL_LOG(CL_LOG_ERROR, connection_status_text);

                  }

                  /* check debug client host name */
                  if (cl_com_compare_hosts(connection->remote->comp_host, connection->local->comp_host) !=
                      CL_RETVAL_OK) {
                     CL_LOG(CL_LOG_ERROR, "new debug client connection is not from local host");
                     client_ok = false;

                     snprintf(tmp_buffer, sizeof(tmp_buffer),
                              MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_LOCAL_HOST_SSUS,
                              connection->remote->comp_host,
                              connection->remote->comp_name,
                              static_cast<uint32_t>(connection->remote->comp_id),
                              connection->local->comp_host);

                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_LOCAL_HOST_CONNECTION, tmp_buffer);

                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

                     /* overwrite and free last error */
                     if (connection->crm_state_error != nullptr) {
                        sge_free(&(connection->crm_state_error));
                     }

                     connection->crm_state_error = strdup(tmp_buffer);

                     if (connection->crm_state_error == nullptr) {
                        connection_status_text = MSG_CL_TCP_FW_LOCAL_HOST_CONNECT_ERROR;
                     } else {
                        connection_status_text = connection->crm_state_error;
                     }
                     CL_LOG(CL_LOG_ERROR, connection_status_text);
                  }

                  if (client_ok) {
                     cl_com_handle_t *handler = nullptr;

                     /* enable debug message creation in handler */
                     /* this is switched off automatically in cl_commlib_handle_debug_clients() */
                     handler = connection->handler;
                     if (handler != nullptr) {
                        CL_LOG(CL_LOG_ERROR, "enable debug client message creation");
                        handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_ALL;
                     }
                  }
               }
            }
         }

         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            cl_com_handle_t *handle = connection->handler;
            /*
             *  check for reserved port security when service is using it
             *
             */
            if (handle != nullptr) {
               if (handle->tcp_connect_mode == CL_TCP_RESERVED_PORT) {
                  int in_port = 0;
                  int ret = 0;
                  if ((ret = cl_com_connection_get_client_socket_in_port(connection, &in_port)) != CL_RETVAL_OK) {
                     CL_LOG_STR(CL_LOG_ERROR, "could not get client in socket connect port:", cl_get_error_text(ret));
                  }
                  if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
                     CL_LOG(CL_LOG_ERROR, "new debug client connection is not from a reserved port");
                     CL_LOG_INT(CL_LOG_ERROR, "client port =", in_port);

                     snprintf(tmp_buffer, sizeof(tmp_buffer),
                              MSG_CL_TCP_FW_STANDARD_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                              connection->remote->comp_host,
                              connection->remote->comp_name,
                              static_cast<uint32_t>(connection->remote->comp_id));
                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION, tmp_buffer);
                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;
                     /* overwrite and free last error */
                     if (connection->crm_state_error != nullptr) {
                        sge_free(&(connection->crm_state_error));
                     }
                     connection->crm_state_error = strdup(tmp_buffer);
                     if (connection->crm_state_error == nullptr) {
                        connection_status_text = MSG_CL_TCP_FW_RESERVED_PORT_CONNECT_ERROR;
                     } else {
                        connection_status_text = connection->crm_state_error;
                     }
                     CL_LOG(CL_LOG_ERROR, connection_status_text);
                  }
               }
            }
         }

#if 0
         /* This code is currently not used but should be used in the future, don't remove it */
                  if (connection->crm_state == CL_CRM_CS_CONNECTED) {
                     if ( connection->handler != nullptr && connection->was_accepted) {
                        /* TODO */
                        /* set check_allowed_host_list to 1 if the commlib should check the
                           allowed host list to enable cl_com_add_allowed_host() calls */
                        int check_allowed_host_list = 0;
                        if (connection->handler->allowed_host_list == nullptr && check_allowed_host_list != 0) {
                           connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_CLIENT_NOT_IN_ALLOWED_HOST_LIST;
                           cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, MSG_CL_TCP_FW_ALLOWED_HOST_LIST_NOT_DEFINED );
                           connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;
                           connection->crm_state = CL_CRM_CS_DENIED;
                           CL_LOG(CL_LOG_ERROR, connection_status_text );
                        } else {
                           int is_ok = 0;
                           if ( check_allowed_host_list != 0) {
                              // the host names are resolved without holding the list's mutex
                              const std::vector<std::string> allowed_hosts =
                                      connection->handler->allowed_host_list->snapshot();
                              for (const std::string &allowed_host : allowed_hosts) {
                                 char* resolved_host = nullptr;
                                 retval = cl_com_cached_gethostbyname(allowed_host.c_str(), &resolved_host, nullptr,
                                                                      nullptr, nullptr);
                                 if (retval == CL_RETVAL_OK && resolved_host != nullptr) {
                                    if(cl_com_compare_hosts(resolved_host, connection->client_host_name) == CL_RETVAL_OK) {
                                       is_ok = 1;
                                       sge_free(&resolved_host);
                                       break;
                                    }
                                 }
                                 sge_free(&resolved_host);
                              }
                           } else {
                              CL_LOG(CL_LOG_INFO,"allowed host list check is not activated");
                              is_ok = 1;
                           }

                           if (is_ok != 1) {
                              connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_CLIENT_NOT_IN_ALLOWED_HOST_LIST;

                              snprintf(tmp_buffer, sizeof(tmp_buffer), MSG_CL_TCP_FW_HOST_X_NOT_IN_ALOWED_HOST_LIST_S, connection->client_host_name);
                              cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, tmp_buffer);

                              connection->crm_state = CL_CRM_CS_DENIED;
                              connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

                              /* overwrite and free last error */
                              if ( connection->crm_state_error != nullptr) {
                                 sge_free(&(connection->crm_state_error));
                              }

                              connection->crm_state_error = strdup(tmp_buffer);
                              if (connection->crm_state_error == nullptr) {
                                 connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_CLIENT_NOT_IN_ALLOWED_HOST_LIST;
                              } else {
                                 connection_status_text = connection->crm_state_error;
                              }
                           }
                        }
                     }
                  }

#endif
         {
            char *tmp_str = nullptr;
            int tmp_retval;
            tmp_retval = cl_com_get_parameter_list_string(&tmp_str);
            if (tmp_retval != CL_RETVAL_OK) {
               return tmp_retval;
            }
            cl_com_transformString2XML(tmp_str, &params);
            sge_free(&tmp_str);
         }

         connect_response_message_size = CL_CONNECT_RESPONSE_MESSAGE_SIZE;
         connect_response_message_size += strlen(connection_status);
         connect_response_message_size += strlen(connection_status_text);

         connect_response_message_size += strlen(connection->remote->comp_host);
         connect_response_message_size += strlen(connection->remote->comp_name);
         connect_response_message_size += cl_util_get_ulong_number_length(connection->remote->comp_id);

         if (params != nullptr) {
            connect_response_message_size += strlen(params);
         }

         gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_response_message_size);

         if (connection->data_buffer_size < (gmsh_message_size + connect_response_message_size + 1)) {
            if (params != nullptr) {
               sge_free(&params);
            }
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         sprintf((char *) connection->data_write_buffer, CL_GMSH_MESSAGE, connect_response_message_size);

         sprintf((char *) &((connection->data_write_buffer)[gmsh_message_size]), CL_CONNECT_RESPONSE_MESSAGE,
                 CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                 connection_status,
                 connection_status_text,
                 connection->remote->comp_host,
                 connection->remote->comp_name,
                 connection->remote->comp_id,
                 params ? params : "");
         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = gmsh_message_size + connect_response_message_size;
         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + timeout;
         connection->data_write_flag = CL_COM_DATA_READY;
         connection->connection_sub_state = CL_COM_READ_SEND_CRM;
         if (params != nullptr) {
            sge_free(&params);
         }
      }
   }

   if (do_write_select) {
      if (connection->connection_sub_state == CL_COM_READ_SEND_CRM) {
         CL_LOG(CL_LOG_INFO, "state is CL_COM_READ_SEND_CRM");

         data_written = 0;
         retval = cl_com_write(connection,
                               &(connection->data_write_buffer[(connection->data_write_buffer_pos)]),  /* position to continue */
                               connection->data_write_buffer_to_send,
                               &data_written);               /* returns the data bytes read */
         connection->data_write_buffer_pos =
                 connection->data_write_buffer_pos + data_written;  /* add data read count to buff position */
         connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - data_written;

         if (retval != CL_RETVAL_OK) {
            return retval;
         }

         if (connection->handler != nullptr) {
            switch (connection->handler->debug_client_setup->dc_mode) {
               /* don't add default case for this switch! */
               case CL_DEBUG_CLIENT_ALL:
               case CL_DEBUG_CLIENT_MSG: {
                  cl_com_message_t *dummy_message = nullptr;
                  cl_com_create_message(&dummy_message);
                  if (dummy_message != nullptr) {
                     dummy_message->message_df = CL_MIH_DF_CRM;
                     dummy_message->message_mat = CL_MIH_MAT_NAK;
                     gettimeofday(&dummy_message->message_insert_time, nullptr);
                     gettimeofday(&dummy_message->message_send_time, nullptr);

                     for (unsigned long crm_pos = 0; crm_pos < connection->data_write_buffer_pos - 3; crm_pos++) {
                        if (connection->data_write_buffer[crm_pos] == '<' &&
                            connection->data_write_buffer[crm_pos + 1] == 'c' &&
                            connection->data_write_buffer[crm_pos + 2] == 'r' &&
                            connection->data_write_buffer[crm_pos + 3] == 'm') {
                           // a copy: the message owns its payload, the write buffer stays the connection's
                           dummy_message->message_length = connection->data_write_buffer_pos - crm_pos;
                           dummy_message->payload = ocs::ByteBuffer::copy_of(&connection->data_write_buffer[crm_pos],
                                                                             dummy_message->message_length);
                           break;
                        }
                     }
                     cl_com_add_debug_message(connection, nullptr, dummy_message);
                     cl_com_free_message(&dummy_message);
                  }
                  break;
               }
               case CL_DEBUG_CLIENT_OFF:
               case CL_DEBUG_CLIENT_APP: {
                  break;
               }
            }
         }

         if (connection->send_message_list->size() == 0) {
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         } else {
            connection->data_write_flag = CL_COM_DATA_READY;
         }
         connection->write_buffer_timeout_time = 0;

         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            connection->connection_state = CL_CONNECTED;  /* That was it! */
            connection->connection_sub_state = CL_COM_WORK;
            gettimeofday(&(connection->connection_connect_time), nullptr);
#if CL_DO_COMMUNICATION_DEBUG
            cl_dump_connection(connection);
#endif
         } else {
            connection->connection_state = CL_CLOSING;  /* That was it! */
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
            CL_LOG(CL_LOG_WARNING, "access to client denied");
#if CL_DO_COMMUNICATION_DEBUG
            cl_dump_connection(connection);
#endif
         }
         connection->statistic->real_bytes_sent =
                 connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;
      }


      if (connection->connection_sub_state == CL_COM_SEND_INIT) {
         unsigned long connect_message_size = 0;
         unsigned long gmsh_message_size = 0;
         unsigned long local_service_port_number = 0;
         int service_port = 0;
         const char *format_type = "";
         const char *flow_type = "";
         const char *autoclose = "";

         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_SEND_INIT");

         if ((retval = cl_com_connection_get_service_port(connection, &service_port)) != CL_RETVAL_OK) {
            return retval;
         }

         local_service_port_number = service_port;

         /* set connecting timeout in private structure */
         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + timeout;

         connect_message_size = CL_CONNECT_MESSAGE_SIZE;

         if (connection->data_format_type == CL_CM_DF_BIN) {
            format_type = CL_CONNECT_MESSAGE_DATA_FORMAT_BIN;
         } else if (connection->data_format_type == CL_CM_DF_XML) {
            format_type = CL_CONNECT_MESSAGE_DATA_FORMAT_XML;
         }
         connect_message_size = connect_message_size + strlen(format_type);

         if (connection->data_flow_type == CL_CM_CT_STREAM) {
            flow_type = CL_CONNECT_MESSAGE_DATA_FLOW_STREAM;
         } else if (connection->data_flow_type == CL_CM_CT_MESSAGE) {
            flow_type = CL_CONNECT_MESSAGE_DATA_FLOW_MESSAGE;
         }
         connect_message_size += strlen(flow_type);

         /* add port length and length of auto close */
         connect_message_size += cl_util_get_ulong_number_length(local_service_port_number);
         if (connection->auto_close_type == CL_CM_AC_ENABLED) {
            autoclose = CL_CONNECT_MESSAGE_AUTOCLOSE_ENABLED;
         } else if (connection->auto_close_type == CL_CM_AC_DISABLED) {
            autoclose = CL_CONNECT_MESSAGE_AUTOCLOSE_DISABLED;
         }
         connect_message_size += strlen(autoclose);

         connect_message_size += strlen(connection->local->comp_host);
         connect_message_size += strlen(connection->local->comp_name);
         connect_message_size += cl_util_get_ulong_number_length(connection->local->comp_id);

         connect_message_size += strlen(connection->remote->comp_host);
         connect_message_size += strlen(connection->remote->comp_name);
         connect_message_size += cl_util_get_ulong_number_length(connection->remote->comp_id);

         gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_message_size);

         if (connection->data_buffer_size < (connect_message_size + gmsh_message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         snprintf((char *) connection->data_write_buffer, connection->data_buffer_size, CL_GMSH_MESSAGE,
                  connect_message_size);
         snprintf((char *) &((connection->data_write_buffer)[gmsh_message_size]),
                  connection->data_buffer_size - gmsh_message_size, CL_CONNECT_MESSAGE,
                  CL_CONNECT_MESSAGE_VERSION,
                  format_type,
                  flow_type,
                  connection->remote->comp_host,
                  connection->remote->comp_name,
                  connection->remote->comp_id,
                  connection->local->comp_host,
                  connection->local->comp_name,
                  connection->local->comp_id,
                  local_service_port_number,
                  autoclose
         );

         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = connect_message_size + gmsh_message_size;
         connection->data_write_flag = CL_COM_DATA_READY;
         connection->connection_sub_state = CL_COM_SEND_CM;
      }

      if (connection->connection_sub_state == CL_COM_SEND_CM) {
         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_SEND_CM");

         data_written = 0;
         retval = cl_com_write(connection,
                               &(connection->data_write_buffer[(connection->data_write_buffer_pos)]),  /* position to continue */
                               connection->data_write_buffer_to_send,
                               &data_written);               /* returns the data bytes read */
         connection->data_write_buffer_pos =
                 connection->data_write_buffer_pos + data_written;  /* add data read count to buff position */
         connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - data_written;

         if (retval != CL_RETVAL_OK) {
            return retval;
         }
         connection->statistic->real_bytes_sent =
                 connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;
         gettimeofday(&now, nullptr);
         connection->read_buffer_timeout_time = now.tv_sec + timeout;
         connection->data_read_buffer_pos = 0;
         connection->data_read_buffer_processed = 0;
         connection->read_gmsh_header->dl = 0;
         connection->data_write_flag = CL_COM_DATA_NOT_READY;
         connection->connection_sub_state = CL_COM_SEND_READ_GMSH;
         connection->write_buffer_timeout_time = 0;
      }
   }

   if (do_read_select) {
      if (connection->connection_sub_state == CL_COM_SEND_READ_GMSH) {
         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_SEND_READ_GMSH");

         /* read in GMSH header (General Message Size Header)*/
         retval = cl_com_read_GMSH(connection, &data_read);

         if (retval != CL_RETVAL_OK) {
            return retval;
         }
         connection->connection_sub_state = CL_COM_SEND_READ_CRM;
      }

      if (connection->connection_sub_state == CL_COM_SEND_READ_CRM) {
         cl_com_handle_t *handler = nullptr;

         CL_LOG(CL_LOG_INFO, "connection state: CL_COM_SEND_READ_CRM");
         CL_LOG_INT(CL_LOG_INFO, "GMSH dl:", (int) connection->read_gmsh_header->dl);

         /* calculate (rest) data size to read = data length - stream buff position */
         data_to_read = connection->read_gmsh_header->dl -
                        (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
         CL_LOG_INT(CL_LOG_INFO, "data to read=", (int) data_to_read);

         if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            CL_LOG(CL_LOG_ERROR, "stream buffer to small");
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         /* is data already in buffer ? */
         if (data_to_read > 0) {
            data_read = 0;
            retval = cl_com_read(connection,
                                 &(connection->data_read_buffer[(connection->data_read_buffer_pos)]),  /* position to continue */
                                 data_to_read,
                                 &data_read);               /* returns the data bytes read */
            connection->data_read_buffer_pos =
                    connection->data_read_buffer_pos + data_read;  /* add data read count to buff position */

            if (retval != CL_RETVAL_OK) {
               return retval;
            }
         }
         retval = cl_xml_parse_CRM(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                                   connection->read_gmsh_header->dl, &crm_message);
         if (retval != CL_RETVAL_OK) {
            cl_com_free_crm_message(&crm_message);
            return retval;
         }

         if (connection->send_message_list->size() == 0) {
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
         } else {
            connection->data_write_flag = CL_COM_DATA_READY;
         }
         connection->read_buffer_timeout_time = 0;

         if (crm_message->cs_condition == CL_CRM_CS_CONNECTED) {
            connection->connection_state = CL_CONNECTED;  /* That was it */
            connection->connection_sub_state = CL_COM_WORK;
            gettimeofday(&(connection->connection_connect_time), nullptr);
#if CL_DO_COMMUNICATION_DEBUG
            cl_dump_connection(connection);
#endif
         } else {
            CL_LOG_INT(CL_LOG_ERROR, "Connect Error:", crm_message->cs_condition);
            CL_LOG_STR(CL_LOG_ERROR, "error:", crm_message->cs_text);
            connection->connection_state = CL_CLOSING;  /* That was it */
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;

            switch (crm_message->cs_condition) {
               case CL_CRM_CS_DENIED:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, crm_message->cs_text);
                  break;
               case CL_CRM_CS_ENDPOINT_NOT_UNIQUE:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, crm_message->cs_text);
                  break;
               default:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_UNKNOWN, crm_message->cs_text);
                  break;
            }
         }

         CL_LOG_STR(CL_LOG_INFO, "remote resolved component host name (local host) :", crm_message->rdata->comp_host);
         CL_LOG_STR(CL_LOG_INFO, "local resolved component host name (local host) :", connection->local->comp_host);

         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + connection->data_read_buffer_pos;

         if (cl_com_compare_hosts(crm_message->rdata->comp_host, connection->local->comp_host) != CL_RETVAL_OK) {
            CL_LOG(CL_LOG_ERROR, "host names are not resolved equal");
            connection->connection_state = CL_CLOSING;  /* That was it */
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
         }

         if (connection->local->comp_id == 0) {
            connection->local->comp_id = crm_message->rdata->comp_id;
            CL_LOG_INT(CL_LOG_INFO, "requested local component id from server is", (int) connection->local->comp_id);
         }

         // here we fetch the parameter from crm_message,
         // parse it into tokens and
         // set the parameter list values
         if (crm_message->params != nullptr && *crm_message->params != '\0') {
            for (const std::string_view token : ocs::uti::Tokens(crm_message->params, ":")) {
               ocs::uti::Tokenizer sub_tokens{token, "="};
               const std::optional<std::string> name = sub_tokens.next_string();
               const std::optional<std::string> value = sub_tokens.next_string();
               const char *const name_str = name ? name->c_str() : nullptr;
               const char *const value_str = value ? value->c_str() : nullptr;
               CL_LOG_STR(CL_LOG_INFO, "setting parameter, got from CRM:", name_str);
               CL_LOG_STR(CL_LOG_INFO, "setting value, got from CRM:", value_str);
               cl_com_set_parameter_list_value(name_str, value_str);
            }
         }

         // @todo Why are we setting gdi timeout here?
         //       It is set explicitly from GDI by calling cl_com_set_synchron_receive_timeout()
         //       when it is re-set here to defaults, this overwrites explicit settings
         //       e.g., in sge_shepherd_ijs.cc setting the synchron_receive_timeout to 1.
         //       Testsuite test issue_2372 is testing "gdi_timeout", it works fine with the following
         //       code disabled.
#if 0
         {
            char *gdi_timeout = nullptr;
            cl_com_get_parameter_list_value("gdi_timeout", &gdi_timeout);
            if (gdi_timeout != nullptr) {
               // strict (CS-3438), the code is disabled: a value that is no number keeps the timeout
               if (int timeout = 0; ocs::uti::parse_number(gdi_timeout, timeout)) {
                  cl_com_set_synchron_receive_timeout(connection->handler, timeout);
               }
               sge_free(&gdi_timeout);
            }
         }
#endif

         cl_com_free_crm_message(&crm_message);
         CL_LOG_INT(CL_LOG_INFO, "our local comp_id is:", (int) connection->local->comp_id);

         handler = connection->handler;
         if (handler != nullptr) {
            if (handler->local->comp_id == 0) {
               handler->local->comp_id = connection->local->comp_id;
               CL_LOG_INT(CL_LOG_INFO, "setting handler comp_id to reported client id:", (int) handler->local->comp_id);
               if (handler->service_provider) {
                  CL_LOG_INT(CL_LOG_INFO, "setting service handle comp_id to reported client id:",
                             (int) connection->local->comp_id);
                  handler->service_handler->local->comp_id = connection->local->comp_id;
               }
            }
         } else {
            CL_LOG(CL_LOG_WARNING, "connection has no handler");
         }
      }
   }
   return CL_RETVAL_OK;
}

/* caller has to lock the connection list */
/** @brief Carry an incoming connection through its handshake
 *
 * Drives the #CL_ACCEPTING and #CL_CONNECTING sub states: read the GMSH, read
 * the CM, decide, send the CRM. Returns as soon as it would block, so it is
 * called repeatedly until the connection reaches #CL_CONNECTED.
 *
 * @param connection the connection
 * @param timeout when to give up
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_complete_accept(cl_com_connection_t *connection, long timeout) {
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection->connection_state != CL_ACCEPTING) {
      CL_LOG(CL_LOG_ERROR, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_connection_complete_accept(connection);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Read from a connection, dispatching to its framework
 * @param connection the connection
 * @param message buffer to read into
 * @param size how many bytes are wanted
 * @param only_one_read when set, do a single read call rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_read(cl_com_connection_t *connection, cl_byte_t *message, unsigned long size, unsigned long *only_one_read) {

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_read(connection, message, size, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Carry a connection through the CCM/CCRM exchange
 * @param connection the connection
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_connection_complete_shutdown(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (connection->connection_state != CL_CLOSING) {
      CL_LOG(CL_LOG_ERROR, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }


   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         /* tcp framework does not support this state */
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Write to a connection, dispatching to its framework
 * @param connection the connection
 * @param message the bytes
 * @param size how many
 * @param only_one_write when set, do a single write call rather than looping;
 *        receives how many bytes went out
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_write(cl_com_connection_t *connection, cl_byte_t *message, unsigned long size, unsigned long *only_one_write) {


   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_write(connection, message, size, only_one_write);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

