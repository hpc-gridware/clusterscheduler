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
#include <atomic>
#include <cctype>
#include <cstdarg>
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
#include "uti/ocs_Alloc.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"
#include "uti/ocs_string_format.h"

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
static void cl_dump_connection(cl_com_connection_t *connection);
#endif

static int cl_com_gethostbyname(const char *hostname, std::optional<cl_com_hostent_t> &hostent, int *system_error);

static int cl_com_gethostbyaddr(const struct in_addr *addr, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error_retval);

static bool cl_ingore_timeout = false;

static bool cl_com_is_ip_address_string(const char *hostname, struct in_addr *addr);


/** @brief Are these the same endpoint?
 *
 * The host names are compared in place with ocs_compare_hosts(), without a copy.
 *
 * @param endpoint1 one endpoint
 * @param endpoint2 the other
 * @return 1 when component name, id and host all match, else 0
 */
int cl_com_compare_endpoints(const ocs::comm::EndpointKey &endpoint1, const ocs::comm::EndpointKey &endpoint2) {
   if (endpoint1.comp_id != endpoint2.comp_id || endpoint1.comp_name != endpoint2.comp_name) {
      return 0;
   }
   return ocs_compare_hosts(endpoint1.comp_host, endpoint2.comp_host) == CL_RETVAL_OK ? 1 : 0;
}

#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write an endpoint as debug messages, only with CL_DO_COMMUNICATION_DEBUG
 *
 * @param endpoint the endpoint, may be nullptr
 * @param text a text written in front
 */
void cl_com_dump_endpoint(cl_com_endpoint_t* endpoint, const char* text) {
   if (endpoint == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "endpoint is nullptr");
      return;
   }
   if (text != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s \"%s/%s/%d\"", ocs::uti::or_null(text), endpoint->comp_host.c_str(),
                    endpoint->comp_name.c_str(), (int)endpoint->comp_id);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, " \"%s/%s/%d\"", endpoint->comp_host.c_str(), endpoint->comp_name.c_str(),
                    (int)endpoint->comp_id);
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
   DENTER(COMMD_LAYER);
   if (message == nullptr || *message == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if ((*message)->message_sirm != nullptr) {
      // released with the message
      DPRINTF_LAYER(COMMD_LAYER, "freeing sirm in message struct");
   }
   ocs::uti::destroy(*message);
   DRETURN(CL_RETVAL_OK);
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
   std::string xml_msg_buffer;
   cl_com_debug_message_tag_t debug_message_tag = CL_DMT_MESSAGE;

   std::string sender;
   std::string receiver;
   std::string message_time;
   std::string commlib_time;
   std::string message_tag_number;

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
      ocs::uti::sprintf_assign(message_time, "%.6f", msg_time);

      /* set commlib_time to commlib linger time */
      msg_time = ms->message_send_time.tv_sec + (ms->message_send_time.tv_usec / 1000000.0);
      com_time = msg_time - (ms->message_insert_time.tv_sec + (ms->message_insert_time.tv_usec / 1000000.0));
      ocs::uti::sprintf_assign(commlib_time, "%.6f", com_time);

   } else {
      msg_time = ms->message_receive_time.tv_sec + (ms->message_receive_time.tv_usec / 1000000.0);
      ocs::uti::sprintf_assign(message_time, "%.6f", msg_time);

      if (ms->message_remove_time.tv_sec != 0) {
         com_time = (ms->message_remove_time.tv_sec + (ms->message_remove_time.tv_usec / 1000000.0)) - msg_time;
         ocs::uti::sprintf_assign(commlib_time, "%.6f", com_time);
      } else {
         commlib_time = "-.-";
      }
   }
   if (outgoing) {
      direction = "->";
   }
   if (connection->local != nullptr) {
      snd_host = connection->local->comp_host.c_str();
      snd_comp = connection->local->comp_name.c_str();
      snd_id = connection->local->comp_id;
   }
   if (connection->remote != nullptr) {
      rcv_host = connection->remote->comp_host.c_str();
      rcv_comp = connection->remote->comp_name.c_str();
      rcv_id = connection->remote->comp_id;
   }


   ocs::uti::sprintf_assign(sender, "%s/%s/%lu", snd_host, snd_comp, snd_id);
   ocs::uti::sprintf_assign(receiver, "%s/%s/%lu", rcv_host, rcv_comp, rcv_id);


   if (connection->tag_name_func != nullptr && ms->message_tag != 0) {
      message_tag = connection->tag_name_func(ms->message_tag);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no message tag function set");
   }

   if (handle->debug_client_setup->dc_dump_flag) {
      switch (ms->message_df) {
         case CL_MIH_DF_UNDEFINED:
            break;

         case CL_MIH_DF_BIN: {
            if (cl_util_get_ascii_hex_buffer(reinterpret_cast<unsigned char *>(ms->payload.data()),
                                             ms->payload.size(), &xml_msg_buffer, nullptr) == CL_RETVAL_OK) {
               xml_data = xml_msg_buffer.c_str();
            }
         }
            break;
         default: {
            // the text ends at the first NUL byte of the payload, as it is printed with %s
            if (!ms->payload.empty()) {
               xml_msg_buffer.assign(ms->payload.data(), ms->payload.size());
            }
            xml_data = xml_msg_buffer.c_str();
         }
      }
   }

   if (message_tag == nullptr) {
      ocs::uti::sprintf_assign(message_tag_number, "%lu", ms->message_tag);
      message_tag = message_tag_number.c_str();
   }

   // the line is as long as its fields, nothing is cut
   std::string dm_line;
   ocs::uti::sprintf_assign(dm_line, CL_DEBUG_MESSAGE_FORMAT_STRING,
                            (unsigned long) debug_message_tag,
                            time_now,
                            sender.c_str(),
                            direction,
                            receiver.c_str(),
                            cl_com_get_mih_df_string(ms->message_df),
                            cl_com_get_mih_mat_string(ms->message_mat),
                            message_tag,
                            ms->message_id,
                            ms->message_response_id,
                            ms->message_length,
                            message_time.c_str(),
                            xml_data,
                            info,
                            commlib_time.c_str(),
                            nr_of_connections);

   handle->debug_client_setup->dc_debug_list.append(dm_line);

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
   DENTER(COMMD_LAYER);
   cl_ssl_setup_t *tmp_setup = nullptr;

   if (new_setup == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (*new_setup != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "setup configuration pointer is not nullptr");
      DRETURN(CL_RETVAL_PARAMS);
   }

   switch (ssl_method) {
      case CL_SSL_TLS:
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unsupported ssl method");
         DRETURN(CL_RETVAL_PARAMS);
   }


   tmp_setup = ocs::uti::create<cl_ssl_setup_t>();   // terminates on out of memory (CS-3105)

   tmp_setup->ssl_cert_mode = ssl_cert_mode;
   tmp_setup->ssl_method = ssl_method;

   if (ssl_client_cert_file != nullptr) {
      tmp_setup->ssl_client_cert_file = ssl_client_cert_file;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "client certificate file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (ssl_server_cert_file != nullptr) {
      tmp_setup->ssl_server_cert_file = ssl_server_cert_file;
   } else if (!allow_incomplete) {
      DPRINTF_LAYER(COMMD_LAYER, "server certificate file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (ssl_server_key_file != nullptr) {
      tmp_setup->ssl_server_key_file = ssl_server_key_file;
   } else if (!allow_incomplete) {
      DPRINTF_LAYER(COMMD_LAYER, "server key file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      DRETURN(CL_RETVAL_PARAMS);
   }

   tmp_setup->needs_client_cert = needs_client_cert;
   *new_setup = tmp_setup;

   DRETURN(CL_RETVAL_OK);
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
   // only a name that is not set is handed on as nullptr, so that a setup created incomplete is refused; a name
   // that is set but empty ("", what clients pass for the server files) is copied as "" and accepted
   const auto file = [](const std::optional<std::string> &name) {
      return name ? name->c_str() : nullptr;
   };
   return cl_com_create_ssl_setup(new_setup,
                                  source->ssl_cert_mode,
                                  source->ssl_method,
                                  file(source->ssl_client_cert_file),
                                  file(source->ssl_server_cert_file),
                                  file(source->ssl_server_key_file),
                                  false, source->needs_client_cert);
#endif
      return CL_RETVAL_SSL_NOT_SUPPORTED;
}

/** @brief Release an SSL configuration
 * @param del_setup the configuration, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_ssl_setup(cl_ssl_setup_t **del_setup) {
   DENTER(COMMD_LAYER);
   if (del_setup == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (*del_setup == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }


   ocs::uti::destroy(*del_setup);

   DRETURN(CL_RETVAL_OK);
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
      DPRINTF_LAYER(COMMD_LAYER, "cannot allocate the size announced by the peer, closing the connection: %d",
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

/** @brief Print into a std::string
 *
 * For texts whose length the caller does not know, such as the refusal a connection keeps in
 * cl_com_connection_t::crm_state_error; the string is as long as the text.
 *
 * @param format a printf() format
 * @param ... its arguments
 * @return the text, empty if the format cannot be printed
 */
__attribute__((format(printf, 1, 2))) static std::string ocs_format_text(const char *format, ...) {
   va_list args;
   va_start(args, format);
   va_list measure;
   va_copy(measure, args);
   const int length = vsnprintf(nullptr, 0, format, measure);
   va_end(measure);
   std::string text;
   if (length > 0) {
      text.resize(static_cast<std::size_t>(length));
      vsnprintf(text.data(), text.size() + 1, format, args);
   }
   va_end(args);
   return text;
}

/** @brief Allocate an empty message, without a payload
 *
 * Out of memory terminates the process (CS-3105).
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

/** @brief The serial the next connection gets, see cl_com_connection_t::serial; starts at 1, 0 means none */
static std::atomic<uint64_t> cl_com_next_connection_serial{1};

/** @brief Allocate an empty connection, with a serial number of its own (CS-3522)
 * @param connection receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_create_connection(cl_com_connection_t **connection) {
   if (connection == nullptr || *connection != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // value-initialised: every field zero, the strings empty; out of memory terminates (CS-3105), here and below
   *connection = ocs::uti::create<cl_com_connection_t>();

   /* init connection struct */
   (*connection)->serial = cl_com_next_connection_serial.fetch_add(1, std::memory_order_relaxed);
   (*connection)->check_endpoint_flag = false;
   (*connection)->is_read_selected = false;
   (*connection)->is_write_selected = false;
   (*connection)->check_endpoint_mid = 0;
   (*connection)->crm_state = CL_CRM_CS_UNDEFINED;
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
   (*connection)->shutdown_timeout = 0;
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
   (*connection)->discard_unread_on_close = false;
   (*connection)->is_carrier = false;
   (*connection)->data_format_type = CL_CM_DF_UNDEFINED;

   gettimeofday(&((*connection)->last_transfer_time), nullptr);
   memset(&((*connection)->connection_connect_time), 0, sizeof(struct timeval));
   memset(&((*connection)->connection_close_time), 0, sizeof(struct timeval));

   // the buffers are not initialised, as before; the GMSH header and the statistics are zeroed
   (*connection)->data_read_buffer = std::make_unique_for_overwrite<cl_byte_t[]>((*connection)->data_buffer_size);
   (*connection)->data_write_buffer = std::make_unique_for_overwrite<cl_byte_t[]>((*connection)->data_buffer_size);
   (*connection)->read_gmsh_header = std::make_unique<cl_com_GMSH_t>();
   (*connection)->statistic = std::make_unique<cl_com_con_statistic_t>();
   gettimeofday(&((*connection)->statistic->last_update), nullptr);

   (*connection)->received_message_list.reset(ocs::uti::create<ocs::comm::MessageList>());
   (*connection)->send_message_list.reset(ocs::uti::create<ocs::comm::MessageList>());

   /* set application callback function pionters */
   cl_com_setup_callback_functions(*connection);

   return CL_RETVAL_OK;
}

#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write the state of a connection as debug messages, only with CL_DO_COMMUNICATION_DEBUG
 *
 * @param connection the connection, may be nullptr
 */
static void cl_dump_connection(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "connection is nullptr");
   } else {
      if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER ) {
         cl_com_dump_endpoint(connection->local.get(),    "local:    ");
         cl_com_dump_endpoint(connection->remote.get(),   "remote:   ");
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "this is local service handler:");
         cl_com_dump_endpoint(connection->local.get(), "local:    ");
      }
      DPRINTF_LAYER(COMMD_LAYER, "elements in received_message_list: %d",
                    (int)connection->received_message_list->size());
      DPRINTF_LAYER(COMMD_LAYER, "elements in send_message_list: %d", (int)connection->send_message_list->size());
      if (connection->handler == nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "no handler pointer is set");
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "handler pointer is set");
      }

      DPRINTF_LAYER(COMMD_LAYER, "framework_type: %s", cl_com_get_framework_type(connection));
      DPRINTF_LAYER(COMMD_LAYER, "connection_type: %s", ocs::uti::or_null(cl_com_get_connection_type(connection)));
      DPRINTF_LAYER(COMMD_LAYER, "service_handler_flag: %s",
                    ocs::uti::or_null(cl_com_get_service_handler_flag(connection)));
      DPRINTF_LAYER(COMMD_LAYER, "data_write_flag: %s", ocs::uti::or_null(cl_com_get_data_write_flag(connection)));
      DPRINTF_LAYER(COMMD_LAYER, "data_read_flag: %s", ocs::uti::or_null(cl_com_get_data_read_flag(connection)));
      DPRINTF_LAYER(COMMD_LAYER, "connection_state: %s", cl_com_get_connection_state(connection));
      DPRINTF_LAYER(COMMD_LAYER, "data_flow_type: %s", ocs::uti::or_null(cl_com_get_data_flow_type(connection)));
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
   DPRINTF_LAYER(COMMD_LAYER, "undefined connection type");
   return "unknown";
}

/** @brief Whether a connection is the listening socket, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_service_handler_flag(cl_com_connection_t *connection) { /* CR check */
   if (connection == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         DPRINTF_LAYER(COMMD_LAYER, "undefined service handler flag type");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         DPRINTF_LAYER(COMMD_LAYER, "undefined data write flag type");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         DPRINTF_LAYER(COMMD_LAYER, "undefined data read flag type");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
   DPRINTF_LAYER(COMMD_LAYER, "undefined marked to close flag type");
   return "unknown";
}

/** @brief Name of a connection's sub state
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_connection_sub_state(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
   DPRINTF_LAYER(COMMD_LAYER, "undefined marked to close flag type");
   return "UNEXPECTED CONNECTION SUB STATE";
}

/** @brief Whether a connection is stream or message oriented, as a name
 * @param connection the connection
 * @return a static string
 */
const char *cl_com_get_data_flow_type(cl_com_connection_t *connection) {  /* CR check */
   if (connection == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         DPRINTF_LAYER(COMMD_LAYER, "undefined data flow flag type");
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
 *
 * @note Has no DENTER on purpose: it is called from signal handlers, and the trace output is not
 *       async-signal-safe (CS-3586).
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
bool cl_com_get_ignore_timeouts_flag() {
   if (cl_ingore_timeout) {
      DPRINTF_LAYER(COMMD_LAYER, "ignoring all communication timeouts");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection->connection_state != CL_DISCONNECTED &&
       connection->connection_state != CL_OPENING) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "connection state: %s", cl_com_get_connection_state(connection));
   DPRINTF_LAYER(COMMD_LAYER, "connection sub state: %s", cl_com_get_connection_sub_state(connection));
#endif

   /* starting this function the first time */
   if (connection->connection_state == CL_DISCONNECTED) {
      if (remote_endpoint == nullptr ||
          local_endpoint == nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "endpoint pointer parameter not initialized");
         return CL_RETVAL_PARAMS;
      }

      /* check endpoint structure pointer to be free */
      if (connection->local != nullptr ||
          connection->remote != nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }

      /* copy the endpoint structures */
      connection->remote.reset(cl_com_dup_endpoint(remote_endpoint));
      connection->local.reset(cl_com_dup_endpoint(local_endpoint));

      /* check comp ids */
      if (connection->remote->comp_id == 0) {
         connection->remote.reset();
         connection->local.reset();
         DPRINTF_LAYER(COMMD_LAYER, "remote endpoint id can not be 0");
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
         if (cl_com_get_known_endpoint_port(connection->remote.get(), &tcp_port) == CL_RETVAL_OK) {
            if ((retval = cl_com_connection_set_connect_port(connection, tcp_port)) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "could not set connect port");
               return retval;
            }
            DPRINTF_LAYER(COMMD_LAYER, "using port: %d", (int) tcp_port);
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "endpoint port not found");
         }


         if (cl_com_get_known_endpoint_autoclose_mode(connection->remote.get(), &autoclose) == CL_RETVAL_OK) {
            if (autoclose == CL_CM_AC_ENABLED) {
               connection->auto_close_type = autoclose;
            }
            switch (connection->auto_close_type) {
               case CL_CM_AC_ENABLED:
                  DPRINTF_LAYER(COMMD_LAYER, "autoclose is enabled");
                  break;
               case CL_CM_AC_DISABLED:
                  DPRINTF_LAYER(COMMD_LAYER, "autoclose is disabled");
                  break;
               default:
                  DPRINTF_LAYER(COMMD_LAYER, "unexpected autoclose value");
            }
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "endpoint autoclose mode not found");
         }
      }

      /* check if connection count is reached */
      if (connection->handler != nullptr) {
         if (connection->handler->max_connection_count_reached) {
            DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_MAX_CON_COUNT_REACHED));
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
               DPRINTF_LAYER(COMMD_LAYER, "connect error");
               connection->connection_type = CL_COM_UNDEFINED;
            }
            return retval;
         }
         case CL_CT_UNDEFINED: {
            DPRINTF_LAYER(COMMD_LAYER, "undefined framework type");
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

      DPRINTF_LAYER(COMMD_LAYER, "CLOSING CONNECTION");
#if CL_DO_COMMUNICATION_DEBUG
      cl_dump_connection(*connection);
#endif

      /* rcv messages list */
      if ((*connection)->received_message_list != nullptr) {
         ocs::comm::MessageList::Lock received_list_lock = (*connection)->received_message_list->lock();
         while ((message = (*connection)->received_message_list->take_first(received_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_READY) {
               DPRINTF_LAYER(COMMD_LAYER, "unread message for this connection in received message list");
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "uncompled received message in received messages list");
               DPRINTF_LAYER(COMMD_LAYER, "message state: %d", message->message_state);
            }
            /* delete elem */
            DPRINTF_LAYER(COMMD_LAYER, "deleting message");
            cl_com_free_message(&message);
         }
         received_list_lock.unlock();
         (*connection)->received_message_list.reset();
      }

      /* snd messages list */
      if ((*connection)->send_message_list != nullptr) {
         ocs::comm::MessageList::Lock send_list_lock = (*connection)->send_message_list->lock();
         while ((message = (*connection)->send_message_list->take_first(send_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_PROTOCOL && message->message_ack_flag == 1 &&
                !message->message_ack_awaited) {
               // delivered and acknowledged, only the application did not check it; no longer holds up a close
               DPRINTF_LAYER(COMMD_LAYER, "acknowledged message not checked by the application: %d",
                             (int) message->message_id);
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "unsent message for this connection in send message list");
               DPRINTF_LAYER(COMMD_LAYER, "message state: %d", message->message_state);
               DPRINTF_LAYER(COMMD_LAYER, "deleting message");
            }
            cl_com_free_message(&message);
         }
         send_list_lock.unlock();
         (*connection)->send_message_list.reset();
      }

      (*connection)->remote.reset();
      (*connection)->local.reset();
      (*connection)->client_dst.reset();

      (*connection)->data_read_buffer.reset();
      (*connection)->data_write_buffer.reset();
      (*connection)->read_gmsh_header.reset();
      (*connection)->data_flow_type = CL_CM_CT_UNDEFINED;

      (*connection)->statistic.reset();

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
      ocs::uti::destroy(*connection);
      return retval;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
   }
   return CL_RETVAL_PARAMS;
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
   std::erase_if(handle->parked_connections, [handle, &received_queue_lock](cl_com_connection_t *carrier) {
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
ocs_comm_park_ready_messages(cl_com_handle_t *handle, cl_com_connection_t *connection,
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
   cl_com_connection_t *carrier = ocs::uti::create<cl_com_connection_t>();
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
void
ocs_comm_discard_parked_connections(cl_com_handle_t *handle) {
   if (handle == nullptr || handle->received_message_queue == nullptr) {
      return;
   }
   // lock order: messages ready mutex, received message queue, received message list (@ref commlib_lock_order)
   ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
   const ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
   for (cl_com_connection_t *carrier : handle->parked_connections) {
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
            ret_val = cl_com_connection_complete_shutdown(connection);
            if (ret_val != CL_RETVAL_OK) {
               if (connection->connection_close_time.tv_sec <= now.tv_sec ||
                   timeout_flag) {
                  DPRINTF_LAYER(COMMD_LAYER, "close connection timeout - skipping another connection shutdown");
                  connection->connection_sub_state = CL_COM_SHUTDOWN_DONE;
               } else {
                  if (ret_val == CL_RETVAL_UNCOMPLETE_READ || ret_val == CL_RETVAL_UNCOMPLETE_WRITE) {
                     DPRINTF_LAYER(COMMD_LAYER, "cl_com_connection_complete_shutdown() returned: %s",
                                   cl_get_error_text(ret_val));
                     return false; /* skip this connection this time */
                  }
                  DPRINTF_LAYER(COMMD_LAYER, "skipping another connection shutdown, last one returned: %s",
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
   const std::vector<cl_com_connection_t *> to_close = handle->connection_list->take_if(connection_list_lock,
                                                                                         close_state);
   connection_list_lock.unlock();

   /* ATTENTION: This code is executed without having the connection list lock !!! */
   if (!to_close.empty() || handle->parked_connection_count.load(std::memory_order_relaxed) != 0) {
      // lock order: messages ready mutex, received message queue, received message list (@ref commlib_lock_order)
      ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", &handle->messages_ready_mutex);
      ocs::comm::ReceivedMessageQueue::Lock received_queue_lock = handle->received_message_queue->lock();
      ocs_comm_free_drained_carriers(handle, received_queue_lock);
      for (cl_com_connection_t *connection : to_close) {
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
         if ((ret_val = cl_com_close_connection(&connection)) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "error closing connection");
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
      DPRINTF_LAYER(COMMD_LAYER, "got no valid port: %d", *fd);
      ret_val = CL_RETVAL_NO_PORT_ERROR;
   }
   if (ret_val != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "Cannot get fd for connection: %s", cl_get_error_text(ret_val));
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
 * If the connection or the file handle is not valid, "not connected"
 * is returned.
 *
 * @param connection the commlib connection object
 * @return the formatted IP address, e.g. "192.168.1.42", or "not connected"
 */
std::string cl_com_connection_get_ip(cl_com_connection_t *connection) {
   int fd = -1;
   if (cl_com_connection_get_fd(connection, &fd) == CL_RETVAL_OK) {
      struct sockaddr_in peer_addr;
      socklen_t len = sizeof(peer_addr);
      if (getpeername(fd, (struct sockaddr *)&peer_addr, &len) == 0) {
         char ip_buf[INET_ADDRSTRLEN];
         inet_ntop(AF_INET, &peer_addr.sin_addr, ip_buf, sizeof(ip_buf));
         return ip_buf;
      }
   }

   return "not connected";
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

   ocs::uti::destroy(*statistic);
   return CL_RETVAL_OK;

}

/** @brief Take the part of a resolver result the commlib uses
 *
 * Copies the official name, the aliases and the addresses; the addresses stay in network byte order. The commlib
 * knows IPv4 only, the addresses of any other family are left out instead of cut to 4 bytes (CS-3501).
 *
 * @param he the resolver result
 * @return the name, the aliases and the addresses of @p he
 */
cl_com_hostent_t ocs_commlib_hostent_value(const struct hostent &he) {
   cl_com_hostent_t value;
   if (he.h_name != nullptr) {
      value.name = he.h_name;
   }
   for (char **alias = he.h_aliases; alias != nullptr && *alias != nullptr; ++alias) {
      value.aliases.emplace_back(*alias);
   }
   const bool is_ipv4 = he.h_addrtype == AF_INET && he.h_length == static_cast<int>(sizeof(struct in_addr));
   for (char **address = he.h_addr_list; is_ipv4 && address != nullptr && *address != nullptr; ++address) {
      struct in_addr in{};
      memcpy(&in, *address, sizeof(in));
      value.addresses.push_back(in);
   }
   return value;
}

/** @brief Release a host cache entry
 * @param hostspec the entry, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_hostspec(cl_com_host_spec_t **hostspec) {

   if (hostspec == nullptr || *hostspec == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   delete *hostspec;
   *hostspec = nullptr;
   return CL_RETVAL_OK;
}

/** @brief The name of a resolver error code
 * @param h_error the `h_errno` value
 * @return its name as a string literal the caller must not free, or nullptr for a code that is not known
 */
const char *cl_com_get_h_error_string(const int h_error) {

   if (h_error == HOST_NOT_FOUND) {
      return "h_errno = HOST_NOT_FOUND";
   } else if (h_error == TRY_AGAIN) {
      return "h_errno = TRY_AGAIN";
   } else if (h_error == NO_RECOVERY) {
      return "h_errno = NO_RECOVERY";
   } else if (NO_DATA == NO_ADDRESS && h_error == NO_DATA) {
      return "h_errno = NO_DATA or NO_ADDRESS";
   } else if (h_error == NO_DATA) {
      return "h_errno = NO_DATA";
   } else if (h_error == NO_ADDRESS) {
      return "h_errno = NO_ADDRESS";
   }
   return nullptr;
}

/** @brief Resolve the local host
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_gethostname(std::string *unique_hostname, struct in_addr *copy_addr, struct hostent **he_copy,
                       int *system_error_value) {  /* CR check */
   DENTER(COMMD_LAYER);

   // target of gethostname(), a fixed system buffer
   char localhostname[CL_MAXHOSTNAMELEN + 1];

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   errno = 0;
   if (gethostname(localhostname, CL_MAXHOSTNAMELEN) != 0) {
      if (system_error_value != nullptr) {
         *system_error_value = errno;
      }
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_LOCAL_HOSTNAME_ERROR));
      DRETURN(CL_RETVAL_LOCAL_HOSTNAME_ERROR);
   }
   // POSIX leaves a cut name unterminated
   localhostname[CL_MAXHOSTNAMELEN] = '\0';
   DPRINTF_LAYER(COMMD_LAYER, "local gethostname() returned: %s", ocs::uti::or_null(localhostname));
   DRETURN(cl_com_cached_gethostbyname(localhostname, unique_hostname, copy_addr, he_copy, system_error_value));
}

/** @brief Resolve a host name without the cache
 *
 * A name that is an IP address string is first resolved to the name of that address, and that name is resolved.
 *
 * @param hostname_unresolved the name
 * @param hostent             set to the resolver result on success, reset otherwise
 * @param system_error        receives the error the resolver reports, may be nullptr
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS, #CL_RETVAL_UNKNOWN_HOST_ERROR, #CL_RETVAL_IP_NOT_RESOLVED_ERROR
 */
static int cl_com_gethostbyname(const char *hostname_unresolved, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error) {
   hostent.reset();
   if (hostname_unresolved == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   /* check if the incoming hostname is an ip address string */
   const char *hostname = hostname_unresolved;
   std::string name_of_address;
   if (struct in_addr tmp_addr{}; cl_com_is_ip_address_string(hostname_unresolved, &tmp_addr)) {
      std::optional<cl_com_hostent_t> by_address;
      DPRINTF_LAYER(COMMD_LAYER, "got ip address string as host name argument");
      if (const int ret_val = cl_com_gethostbyaddr(&tmp_addr, by_address, nullptr); ret_val != CL_RETVAL_OK) {
         return ret_val;
      }
      name_of_address = std::move(by_address->name);
      hostname = name_of_address.c_str();
      DPRINTF_LAYER(COMMD_LAYER, "ip address string  : %s", ocs::uti::or_null(hostname_unresolved));
      DPRINTF_LAYER(COMMD_LAYER, "resulting host name: %s", ocs::uti::or_null(hostname));
   }

   struct hostent *he = sge_gethostbyname(hostname, system_error);
   if (he == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   }
   hostent = ocs_commlib_hostent_value(*he);
   sge_free_hostent(&he);
   // no address, or none of the IPv4 family (CS-3501): the callers take the first address
   if (hostent->addresses.empty()) {
      hostent.reset();
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }
#if CL_DO_COMMUNICATION_DEBUG
   cl_com_print_host_info(&*hostent);
#endif
   return CL_RETVAL_OK;
}

/** @brief Resolve an address without the cache
 *
 * @param addr                the address, in network byte order
 * @param hostent             set to the resolver result on success, reset otherwise
 * @param system_error_retval receives the error the resolver reports, may be nullptr
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS, #CL_RETVAL_UNKNOWN_HOST_ERROR, #CL_RETVAL_IP_NOT_RESOLVED_ERROR
 */
static int cl_com_gethostbyaddr(const struct in_addr *addr, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error_retval) {
   hostent.reset();
   if (addr == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   struct hostent *he = sge_gethostbyaddr(addr, system_error_retval);
   if (he == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   }
   hostent = ocs_commlib_hostent_value(*he);
   sge_free_hostent(&he);
   // no address, or none of the IPv4 family (CS-3501): the callers take the first address
   if (hostent->addresses.empty()) {
      hostent.reset();
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }
#if CL_DO_COMMUNICATION_DEBUG
   cl_com_print_host_info(&*hostent);
#endif
   return CL_RETVAL_OK;
}

/** @brief A host name in the form host names are compared in
 *
 * The form is the name followed by an optional suffix, a dot and the default domain; two forms are compared
 * without building a string of either.
 */
struct OcsHostCompareForm {
   std::string_view name;     ///< the name, or its part up to the first dot
   std::string_view domain;   ///< the default domain to append after a dot, empty for none
};

/** @brief The compare form of a host name
 *
 * #CL_SHORT cuts the name at its first dot; #CL_LONG appends the default domain to a name without a dot. The form
 * views @p host and @p domain, so it must not outlive them.
 *
 * @param host the name
 * @param method short or fully qualified comparison
 * @param domain the default domain, empty for none
 * @param[out] form receives the compare form
 * @return #CL_RETVAL_OK, or #CL_RETVAL_UNKNOWN for an unknown method
 */
static int ocs_host_compare_form(const std::string_view host, const cl_host_resolve_method_t method,
                                 const std::string_view domain, OcsHostCompareForm &form) {
   switch (method) {
      case CL_SHORT:
         form = {host.substr(0, host.find('.')), {}};
         return CL_RETVAL_OK;
      case CL_LONG:
         if (host.find('.') != std::string_view::npos) {
            // a long name stays as it is
            form = {host, {}};
         } else if (domain.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "can't compare a short host name as a long one without default domain");
            form = {host, {}};
         } else {
            form = {host, domain};
         }
         return CL_RETVAL_OK;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unexpected hostname resolve method");
         return CL_RETVAL_UNKNOWN;
   }
}

/** @brief Whether two compare forms denote the same name, ignoring case as strcasecmp() does
 * @param one a form
 * @param other the other form
 * @return true if the names are equal
 */
static bool ocs_host_compare_forms_equal(const OcsHostCompareForm &one, const OcsHostCompareForm &other) {
   const auto length = [](const OcsHostCompareForm &form) {
      return form.name.size() + (form.domain.empty() ? 0 : form.domain.size() + 1);
   };
   const auto at = [](const OcsHostCompareForm &form, const std::size_t pos) {
      if (pos < form.name.size()) {
         return form.name[pos];
      }
      return pos == form.name.size() ? '.' : form.domain[pos - form.name.size() - 1];
   };
   const std::size_t size = length(one);
   if (size != length(other)) {
      return false;
   }
   for (std::size_t pos = 0; pos < size; pos++) {
      if (tolower(static_cast<unsigned char>(at(one, pos))) != tolower(static_cast<unsigned char>(at(other, pos)))) {
         return false;
      }
   }
   return true;
}

/** @brief Tell whether a cached host name is the host being forgotten
 *
 * @param name      a name of a cache entry, empty for none
 * @param wanted    the compare form of the name of the host being forgotten
 * @param method    the resolve method of the host list
 * @param domain    the default domain of the host list, empty for none
 * @return true if the names denote the same host
 */
static bool cl_com_host_list_name_matches(const std::string &name, const OcsHostCompareForm &wanted,
                                          const cl_host_resolve_method_t method, const std::string_view domain) {
   if (name.empty()) {
      return false;
   }
   OcsHostCompareForm form;
   return ocs_host_compare_form(name, method, domain, form) == CL_RETVAL_OK &&
          ocs_host_compare_forms_equal(form, wanted);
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
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS, or CL_RETVAL_UNKNOWN for an unknown resolve method
 */
int cl_com_host_list_forget_host(const char *hostname, int *removed) {
   DENTER(COMMD_LAYER);
   if (removed != nullptr) {
      *removed = 0;
   }
   if (hostname == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      // no cache, nothing to forget
      DRETURN(CL_RETVAL_OK);
   }

   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   OcsHostCompareForm wanted;
   if (const int ret_val = ocs_host_compare_form(hostname, config.resolve_method, config.local_domain_name, wanted);
       ret_val != CL_RETVAL_OK) {
      DRETURN(ret_val);
   }
   const auto matches = [&config, &wanted](const cl_com_host_spec_t &spec) {
      return cl_com_host_list_name_matches(spec.unresolved_name, wanted, config.resolve_method,
                                           config.local_domain_name) ||
             cl_com_host_list_name_matches(spec.resolved_name, wanted, config.resolve_method,
                                           config.local_domain_name);
   };

   // first the entries of the name, and the addresses they hold
   std::vector<in_addr_t> addresses;
   for (const ocs::comm::HostSpecPtr &spec : host_list->entries(host_list_lock)) {
      if (spec->address && matches(*spec)) {
         addresses.push_back(spec->address->s_addr);
      }
   }

   // then remove every entry which holds the name or one of these addresses
   const std::size_t count = host_list->remove_if(host_list_lock, [&](const cl_com_host_spec_t &spec) {
      bool forget = matches(spec);
      if (!forget && spec.address) {
         forget = std::find(addresses.begin(), addresses.end(), spec.address->s_addr) != addresses.end();
      }
      if (forget) {
         if (!spec.unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "removing host entry: %s", spec.unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "removing address entry of host: %s",
                          ocs::uti::or_null(!spec.resolved_name.empty() ? spec.resolved_name.c_str() : "(unresolved)"));
         }
      }
      return forget;
   });
   host_list_lock.unlock();

   if (removed != nullptr) {
      *removed = static_cast<int>(count);
   }
   DRETURN(CL_RETVAL_OK);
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
   DENTER(COMMD_LAYER);
   if (local_domain_name == nullptr && method == CL_LONG) {
      DPRINTF_LAYER(COMMD_LAYER, "can't compare short host names without default domain when method is CL_LONG");
   }
   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "communication library setup error");
      DRETURN(CL_RETVAL_PARAMS);
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   config.local_domain_name = local_domain_name != nullptr ? local_domain_name : "";
   if (config.domain() != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "using local domain name: %s", ocs::uti::or_null(config.domain()));
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no local domain specified");
   }

   config.resolve_method = method;
   switch (config.resolve_method) {
      case CL_SHORT:
         DPRINTF_LAYER(COMMD_LAYER, "using short hostname for host compare operations");
         break;
      case CL_LONG:
         DPRINTF_LAYER(COMMD_LAYER, "using long hostname for host compare operations");
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "undefined resolving method");
         break;
   }
   host_list_lock.unlock();
   DRETURN(CL_RETVAL_OK);
}

/** @brief Are these the same host? Names given as views
 *
 * Compares according to the configured resolve method - short names up to the
 * first dot, or fully qualified. This is why two spellings of one host do not
 * produce two endpoints.
 *
 * Host name comparison is on the path of every connection; the names are compared in place, only the default
 * domain is copied. Without a host list (before cl_com_setup_commlib()) the names are compared as they are,
 * ignoring case.
 *
 * The host list is locked by a scoped guard only while the resolve method and the domain are copied.
 *
 * @param host1 one name
 * @param host2 the other
 * @return #CL_RETVAL_OK if they are the same host, #CL_RETVAL_UNKNOWN if not or for an unknown resolve method
 */
int ocs_compare_hosts(const std::string_view host1, const std::string_view host2) {
   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "communication library setup error, just do strcasecmp()");
      return ocs_host_compare_forms_equal({host1, {}}, {host2, {}}) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN;
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);
   const cl_host_resolve_method_t resolve_method = config.resolve_method;
   const std::string local_domain_name = config.local_domain_name;
   host_list_lock.unlock();

   OcsHostCompareForm form1;
   OcsHostCompareForm form2;
   if (const int retval = ocs_host_compare_form(host1, resolve_method, local_domain_name, form1);
       retval != CL_RETVAL_OK) {
      return retval;
   }
   if (const int retval = ocs_host_compare_form(host2, resolve_method, local_domain_name, form2);
       retval != CL_RETVAL_OK) {
      return retval;
   }

#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "compareing host 1: %s", std::string(host1).c_str());
   DPRINTF_LAYER(COMMD_LAYER, "compareing host 2: %s", std::string(host2).c_str());
#endif
   return ocs_host_compare_forms_equal(form1, form2) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN;
}

/** @brief Are these the same host?
 *
 * See ocs_compare_hosts(), which this calls for two names that are set.
 *
 * @param host1 one name
 * @param host2 the other
 * @return #CL_RETVAL_OK if they are the same host, #CL_RETVAL_UNKNOWN if not or for an unknown resolve method,
 *         #CL_RETVAL_PARAMS for a nullptr name
 */
int cl_com_compare_hosts(const char *host1, const char *host2) {
   if (host1 == nullptr || host2 == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return ocs_compare_hosts(host1, host2);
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
      DPRINTF_LAYER(COMMD_LAYER, "got nullptr pointer for hostname parameter");
      return false;
   }

   if (inet_pton(AF_INET, resolve_hostname, addr) != 1) {
      return false;
   }
   if (addr->s_addr == INADDR_BROADCAST) {
      DPRINTF_LAYER(COMMD_LAYER, "got ip address 255.255.255.255 as host name!");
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

/** @brief Make a `struct hostent` from a resolver result held by value
 *
 * The public interface hands a resolver result out as a `struct hostent`. It is assembled on the stack and handed
 * to sge_copy_hostent(), which makes the allocation match what sge_free_hostent() expects. The address type is
 * `AF_INET`, the address length that of `struct in_addr`, as the resolver reports them for IPv4.
 *
 * @param value the resolver result
 * @return a hostent the caller owns, or nullptr
 */
static struct hostent *ocs_commlib_hostent_copy(const cl_com_hostent_t &value) {
   std::vector<char *> aliases;
   aliases.reserve(value.aliases.size() + 1);
   for (const std::string &alias : value.aliases) {
      aliases.push_back(const_cast<char *>(alias.c_str()));
   }
   aliases.push_back(nullptr);

   std::vector<struct in_addr> addresses(value.addresses);
   std::vector<char *> addr_list;
   addr_list.reserve(addresses.size() + 1);
   for (struct in_addr &address : addresses) {
      addr_list.push_back(reinterpret_cast<char *>(&address));
   }
   addr_list.push_back(nullptr);

   struct hostent he{};
   he.h_name = const_cast<char *>(value.name.c_str());
   he.h_aliases = aliases.data();
   he.h_addrtype = AF_INET;
   he.h_length = sizeof(struct in_addr);
   he.h_addr_list = addr_list.data();

   return sge_copy_hostent(&he);
}

/** @brief Make a `struct hostent` for a name and an address that were never looked up
 *
 * A caller asking for a hostent gets one whether the answer came from a name service or from the format, so
 * taking the shortcut stays invisible to it.
 *
 * @param name the host name
 * @param addr the address, in network byte order
 * @return a hostent the caller owns, or nullptr
 */
static struct hostent *cl_com_make_hostent(const char *name, const struct in_addr *addr) {
   return ocs_commlib_hostent_copy(cl_com_hostent_t{name, {}, {*addr}});
}

/** @brief Build a host name from an address, the way back from cl_com_address_from_hostname()
 *
 * The octets are put into the format in the order they appear, so a name built here is
 * a name that function accepts again.
 *
 * @param addr the address, in network byte order
 * @param format the name format, a printf format holding exactly four `%d`
 * @return the name, or an empty string when the format cannot be filled
 */
static std::string cl_com_hostname_from_address(const struct in_addr *addr, const char *format) {
   const unsigned long host_order = ntohl(addr->s_addr);

   // every "%d" grows to at most three characters, a doubled percent shrinks to one
   const size_t size = strlen(format) + 4 + 1;
   std::string name(size, '\0');

   /* The format is a printf format holding exactly four "%d" and no other conversion.
      That is checked by sge_hostname_format_valid() wherever a format is taken in,
      from the bootstrap file and from the environment alike - an unchecked format
      here would decide what snprintf() reads. */
   const int written = snprintf(name.data(), size, format, (int) ((host_order >> 24) & 0xff),
                                (int) ((host_order >> 16) & 0xff), (int) ((host_order >> 8) & 0xff),
                                (int) (host_order & 0xff));
   if (written < 0) {
      return {};
   }
   name.resize(strlen(name.c_str()));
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
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cached_gethostbyname(const char *unresolved_host, std::string *unique_hostname, struct in_addr *copy_addr,
                                struct hostent **he_copy, int *system_error_value) {
   DENTER(COMMD_LAYER);
   cl_com_host_spec_t *elem_host = nullptr;
   std::shared_ptr<ocs::comm::HostList> hostlist;
   std::string alias_name;
   char *help = nullptr;

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   if (unresolved_host == nullptr || unique_hostname == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_NO_RESOLVE, fail. */
   if (ocs_debug_host_list_contains(cl_com_get_unresolvable_hosts(), unresolved_host)) {
      DPRINTF_LAYER(COMMD_LAYER, "host is in not resolvable host list: %s", ocs::uti::or_null(unresolved_host));
      DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_RESOLVE, use the hostname as
    * the unique hostname and return success. */
   if (ocs_debug_host_list_contains(cl_com_get_resolvable_hosts(), unresolved_host)) {
      DPRINTF_LAYER(COMMD_LAYER, "host is in only resolvable host list: %s", ocs::uti::or_null(unresolved_host));

      *unique_hostname = unresolved_host;

      /* Problem:
       *
       * copy_addr and he_copy will NOT contain any information
       * ======================================================
       *
       * Reason: Can't assume any IP addr or alias names
       */
      DRETURN(CL_RETVAL_OK);
   }

   /* A client whose name carries its address does not need to be looked up, which is
    * the point of the format: the names in question are not in any name service. The
    * name is kept as it was announced, so everything downstream sees the client by
    * the identity it gave. */
   if ((help = (char *) cl_commlib_get_address_from_hostname()) != nullptr) {
      struct in_addr derived_addr{};

      if (cl_com_address_from_hostname(unresolved_host, help, &derived_addr)) {
         DPRINTF_LAYER(COMMD_LAYER, "address taken from host name: %s", ocs::uti::or_null(unresolved_host));

         *unique_hostname = unresolved_host;

         if (copy_addr != nullptr) {
            copy_addr->s_addr = derived_addr.s_addr;
         }

         if (he_copy != nullptr) {
            *he_copy = cl_com_make_hostent(unresolved_host, &derived_addr);
            if (*he_copy == nullptr) {
               unique_hostname->clear();
               DRETURN(CL_RETVAL_MALLOC);
            }
         }

         DRETURN(CL_RETVAL_OK);
      }
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      std::optional<cl_com_hostent_t> myhostent;

      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist, resolving without cache");
      if (const int retval = cl_com_gethostbyname(unresolved_host, myhostent, system_error_value);
          retval != CL_RETVAL_OK) {
         DRETURN(retval);
      }
      *unique_hostname = myhostent->name;
      if (copy_addr != nullptr) {
         *copy_addr = myhostent->addresses.front();
      }
      if (he_copy != nullptr) {
         *he_copy = ocs_commlib_hostent_copy(*myhostent);
      }
      DRETURN(CL_RETVAL_OK);
   }

   /* An empty name is resolved without the cache: there an empty name marks an entry looked up by address. The
    * resolver still runs, for the system error it reports; the result is the one a cached failure gives. */
   if (unresolved_host[0] == '\0') {
      std::optional<cl_com_hostent_t> empty_hostent;
      cl_com_gethostbyname(unresolved_host, empty_hostent, system_error_value);
      DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      cl_com_host_list_refresh(hostlist.get());
   }


   // Virtual host mapping (an alias for an unresolved host name) would be resolved here; it also needs a check
   // in ocs::comm::HostAliasList::add() that the alias is not taken yet.

   /* Try to find unresolved hostname in hostlist */
   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();

   elem_host = hostlist->find(host_list_lock, unresolved_host);
   if (elem_host == nullptr && !alias_name.empty()) {
      elem_host = hostlist->find(host_list_lock, alias_name);
   }

   if (elem_host != nullptr) {
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "found host in cache, unresolved name: %s", ocs::uti::or_null(unresolved_host));
#endif
      if (elem_host->resolved_name.empty()) {
         DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
      }

      if (copy_addr != nullptr && elem_host->hostent) {
         *copy_addr = elem_host->hostent->addresses.front();
      }
      *unique_hostname = elem_host->resolved_name;
      if (he_copy != nullptr && elem_host->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*elem_host->hostent);
      }
      host_list_lock.unlock();
   } else {
      /* resolve the host and add the host to cache */
      int retval = CL_RETVAL_OK;
      struct timeval now;

      if (alias_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "NOT found in cache, unresolved name: %s", ocs::uti::or_null(unresolved_host));
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "NOT found in cache, aliased name: %s", alias_name.c_str());
      }
      host_list_lock.unlock();

      ocs::comm::HostSpecPtr new_spec(new cl_com_host_spec_t{});
      cl_com_host_spec_t *hostspec = new_spec.get();
      hostspec->unresolved_name = alias_name.empty() ? std::string(unresolved_host) : std::move(alias_name);

      retval = cl_com_gethostbyname(hostspec->unresolved_name.c_str(), hostspec->hostent, system_error_value);
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;
      if (hostspec->hostent) {
         hostspec->resolved_name = hostspec->hostent->name;
         hostspec->address = hostspec->hostent->addresses.front();
      }

      host_list_lock.lock();

      /*
       * The name was resolved without the lock, so another thread may have added it in the meantime. Then its
       * entry is used, and the own result is dropped: adding the name a second time would leave two entries,
       * and the hash table would find only the second one (CS-3347).
       */
      if (cl_com_host_spec_t *other = hostlist->find(host_list_lock, hostspec->unresolved_name); other != nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "another thread added the host to the cache meanwhile: %s",
                       hostspec->unresolved_name.c_str());
         hostspec = other;
      } else {
         hostspec = hostlist->append(host_list_lock, std::move(new_spec));
      }

      if (hostspec->resolved_name.empty()) {
         DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
      }

      if (copy_addr != nullptr && hostspec->hostent) {
         *copy_addr = hostspec->hostent->addresses.front();
      }
      *unique_hostname = hostspec->resolved_name;
      if (he_copy != nullptr && hostspec->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*hostspec->hostent);
      }

      host_list_lock.unlock();
   }
#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "resolved name: %s", unique_hostname->c_str());
#endif

   if (auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "resolved name aliased to %s", alias->c_str());
#endif
      *unique_hostname = std::move(*alias);
   }

   DRETURN(CL_RETVAL_OK);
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

   if (hostlist == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist->set_alias_file_changed(false);

   const std::string &alias_file = hostlist->config(lock).host_alias_file;
   if (alias_file.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "host alias file is not specified");
      return CL_RETVAL_NO_ALIAS_FILE;
   }
   if (SGE_STAT(alias_file.c_str(), &sb)) {
      DPRINTF_LAYER(COMMD_LAYER, "host alias file is not existing");
      return CL_RETVAL_ALIAS_FILE_NOT_FOUND;
   }
   fp = fopen(alias_file.c_str(), "r");
   if (!fp) {
      DPRINTF_LAYER(COMMD_LAYER, "can't open host alias file");
      return CL_RETVAL_OPEN_ALIAS_FILE_FAILED;
   }

   std::string line;
   while (ocs_read_line(fp, line)) {
      // a NUL byte ends the line, as it did with fgets()
      const char *const alias_file_buffer = line.c_str();
      if (alias_file_buffer[0] == '#') {
         DPRINTF_LAYER(COMMD_LAYER, "ignoring comment: %s", ocs::uti::or_null(alias_file_buffer));
         continue;
      }

      DPRINTF_LAYER(COMMD_LAYER, "line: %s", ocs::uti::or_null(alias_file_buffer));
      ocs::uti::Tokenizer tokens{alias_file_buffer, alias_delemiters};
      if (std::optional<std::string> main_name = tokens.next_string()) {
         std::optional<cl_com_hostent_t> he;
         if (cl_com_gethostbyname(main_name->c_str(), he, nullptr) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "mainname in alias file is not resolvable: %s", main_name->c_str());
            continue;
         }
         while (hostlist->aliases().remove_alias(*main_name)) {
         }

         while (std::optional<std::string> alias = tokens.next_string()) {
            if (hostlist->aliases().add(*alias, *main_name)) {
               DPRINTF_LAYER(COMMD_LAYER, "\"%s\" aliased to \"%s\"", alias->c_str(), main_name->c_str());
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "alias for host exists already: %s", alias->c_str());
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
      DPRINTF_LAYER(COMMD_LAYER, "host alias file dirty flag is set");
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

   DPRINTF_LAYER(COMMD_LAYER, "checking host entries");
   DPRINTF_LAYER(COMMD_LAYER, "number of cached host entries: %d", static_cast<int>(list_p->size(list_lock)));

   /* max entry life time reached, remove entry */
   list_p->remove_if(list_lock, [&now, entry_life_time](const cl_com_host_spec_t &elem_host) {
      if (static_cast<time_t>(elem_host.creation_time + entry_life_time) >= now.tv_sec) {
         return false;
      }
      if (!elem_host.unresolved_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "entry life timeout for elem: %s", elem_host.unresolved_name.c_str());
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "entry life timeout for addr");
      }
      return true;
   });

   bool resolve_host = false;
   for (const ocs::comm::HostSpecPtr &elem_host : list_p->entries(list_lock)) {
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec) {
         /* max update timeout is reached, resolving entry */
         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "update timeout for elem: %s", elem_host->unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "update timeout for addr");
         }
         resolve_host = true;
      }

      if (elem_host->resolve_error != CL_RETVAL_OK &&
          static_cast<time_t>(elem_host->last_resolve_time + entry_reresolve_time) < now.tv_sec) {
         /* this is only for hosts with error state */
         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "reresolve timeout for elem: %s", elem_host->unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "reresolve timeout for addr");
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
   DPRINTF_LAYER(COMMD_LAYER, "do a list copy");
   std::vector<ocs::comm::HostSpecPtr> copies = list_p->copy_entries(list_lock);
   list_lock.unlock();

   for (ocs::comm::HostSpecPtr &copy : copies) {
      cl_com_host_spec_t *elem_host = copy.get();
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec ||
          elem_host->resolve_error != CL_RETVAL_OK) {
         int resolve_error = CL_RETVAL_OK;
         std::optional<cl_com_hostent_t> hostent;

         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "resolving host: %s", elem_host->unresolved_name.c_str());
            resolve_error = cl_com_gethostbyname(elem_host->unresolved_name.c_str(), hostent, nullptr);
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "resolving addr");
            const struct in_addr *address = elem_host->address ? &*elem_host->address : nullptr;
            resolve_error = cl_com_gethostbyaddr(address, hostent, nullptr);
         }

         // the old result is replaced, a failed lookup leaves none
         elem_host->resolved_name.clear();
         elem_host->hostent = std::move(hostent);
         elem_host->resolve_error = resolve_error;
         elem_host->last_resolve_time = now.tv_sec;
         if (elem_host->hostent) {
            elem_host->resolved_name = elem_host->hostent->name;
            DPRINTF_LAYER(COMMD_LAYER, "host resolved as: %s", elem_host->resolved_name.c_str());
         }
      }
   }

   /* now we have an up-to-date copy of the original host list */
   list_lock.lock();
   list_p->merge_refreshed(list_lock, copies);
   list_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "free list copy");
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
      DPRINTF_LAYER(COMMD_LAYER, "removing non static element (life timeout) with comp host: %s",
                    removed.comp_host.c_str());
   }
   return CL_RETVAL_OK;
}

/** @brief The dotted decimal form of an IPv4 address
 *
 * It does not use inet_ntoa(), which is not thread safe on some platforms. Currently only used for an error
 * message.
 *
 * @param addr the address, in network byte order
 * @return the address as text, or an empty string for nullptr
 */
static std::string cl_com_get_ip_string(const struct in_addr *addr) {
   unsigned long ip, A, B, C, D;

   if (addr == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "one of the parameters is nullptr");
      return {};
   }

   ip = (unsigned long) ntohl(addr->s_addr);

   A = ip / (256 * 256 * 256);
   B = (ip - (A * 256 * 256 * 256)) / (256 * 256);
   C = (ip - (A * 256 * 256 * 256) - (B * 256 * 256)) / 256;
   D = ip - (A * 256 * 256 * 256) - (B * 256 * 256) - (C * 256);

   std::string ip_text;
   ocs::uti::sprintf_assign(ip_text, "%ld.%ld.%ld.%ld", A, B, C, D);
   return ip_text;
}

/**
 * @brief Resolve an address back to a name, through the cache
 *
 * The host list is locked by one scoped guard while the cache is searched and again while a newly resolved entry
 * is appended; the name service is called without the lock (CS-3347). On an error nothing is returned in
 * @p he_copy, also when the name the address resolved to does not resolve back to it.
 *
 * @param addr the address
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_cached_gethostbyaddr_resolve(struct in_addr *addr, std::string *unique_hostname,
                                               struct hostent **he_copy, int *system_error_val) {
   std::shared_ptr<ocs::comm::HostList> hostlist;
   int resolve_name_ok = 0;

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   if (addr == nullptr || unique_hostname == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      std::optional<cl_com_hostent_t> hostent;

      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist, resolving without cache");
      if (const int retval = cl_com_gethostbyaddr(addr, hostent, system_error_val); retval != CL_RETVAL_OK) {
         return retval;
      }
      *unique_hostname = hostent->name;
      if (he_copy != nullptr) {
         *he_copy = ocs_commlib_hostent_copy(*hostent);
      }
      return CL_RETVAL_OK;
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      cl_com_host_list_refresh(hostlist.get());
   }

   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();
   if (const cl_com_host_spec_t *elem_host = hostlist->find_address(host_list_lock, *addr); elem_host != nullptr) {
      if (elem_host->resolved_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "found addr in cache - not resolvable");
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "found addr in cache, resolved name: %s", elem_host->resolved_name.c_str());
#endif

      *unique_hostname = elem_host->resolved_name;
      if (he_copy != nullptr && elem_host->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*elem_host->hostent);
      }
      host_list_lock.unlock();
   } else {
      /* resolve the host and add the host to cache */
      struct timeval now;

      int retval = CL_RETVAL_OK;
      std::string hostname;
      DPRINTF_LAYER(COMMD_LAYER, "addr NOT found in cache");
      host_list_lock.unlock();

      // an entry looked up by address has no unresolved name
      ocs::comm::HostSpecPtr new_spec(new cl_com_host_spec_t{});
      cl_com_host_spec_t *hostspec = new_spec.get();

      hostspec->address = *addr;

      /* resolve host with cl_com_gethostbyaddr() */
      retval = cl_com_gethostbyaddr(addr, hostspec->hostent, system_error_val);
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;

      if (hostspec->hostent) {
         // the entry is not in the list yet, so the name stays valid while the name is resolved
         const char *addr_name = hostspec->hostent->name.c_str();
         /* CHECK for correct resolving */
         retval = cl_com_cached_gethostbyname(addr_name, &hostname, nullptr, he_copy, nullptr);
         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "can't resolve host name %s", ocs::uti::or_null(addr_name));
            sge_free_hostent(he_copy);
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;
            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         resolve_name_ok = 1;
         if (const auto alias = hostlist->aliases().alias_of(addr_name); alias) {
            DPRINTF_LAYER(COMMD_LAYER, "resolved addr name aliased to %s", alias->c_str());
            if (cl_com_compare_hosts(hostname.c_str(), alias->c_str()) != CL_RETVAL_OK) {
               resolve_name_ok = 0;
            }
         } else {
            if (cl_com_compare_hosts(hostname.c_str(), addr_name) != CL_RETVAL_OK &&
                strcasecmp(addr_name, "localhost") != 0) {
               resolve_name_ok = 0;
            }
         }

         /* if names are not equal -> report error */
         if (resolve_name_ok != 1) {     /* hostname compare OK ? */

            /* create application error message */
            const std::string help = cl_com_get_ip_string(addr);
            std::string error_text;
            ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_ADDR_NAME_RESOLVE_HOST_ERROR_SSSS,
                                     help.c_str(),
                                     addr_name,
                                     hostname.c_str(),
                                     addr_name);

            sge_free_hostent(he_copy);
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_GETHOSTADDR_ERROR, error_text.c_str());
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;

            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         /* if names are equal -> perfect ! , return resolved hostname */
         *unique_hostname = std::move(hostname);
      } else {
         /* add dummy host entry */
         host_list_lock.lock();
         hostlist->append(host_list_lock, std::move(new_spec));
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
      // a successful resolution of an address is not cached, as before
   }
#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "resolved name: %s", unique_hostname->c_str());
#endif
   if (auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
      DPRINTF_LAYER(COMMD_LAYER, "resolved name aliased to %s", alias->c_str());
      *unique_hostname = std::move(*alias);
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
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param he_copy receives a copy of the resolver result, may be nullptr; `*he_copy` must be nullptr, a result the
 *        caller still holds there is a parameter error and is left alone (CS-3468)
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_cached_gethostbyaddr(struct in_addr *addr, std::string *unique_hostname, struct hostent **he_copy,
                                int *system_error_val) {
   DENTER(COMMD_LAYER);
   // the caller's hostent is not ours to free: refuse it before the fallback below could (CS-3468)
   if (he_copy != nullptr && *he_copy != nullptr) {
      if (unique_hostname != nullptr) {
         unique_hostname->clear();
      }
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      DRETURN(CL_RETVAL_PARAMS);
   }
   const int ret = cl_com_cached_gethostbyaddr_resolve(addr, unique_hostname, he_copy, system_error_val);
   if (ret == CL_RETVAL_OK || addr == nullptr || unique_hostname == nullptr) {
      DRETURN(ret);
   }

   const char *format = cl_commlib_get_address_from_hostname();
   if (format == nullptr) {
      DRETURN(ret);
   }

   // the step above reports a failure and left the name empty; a resolver result it made itself goes first
   if (he_copy != nullptr && *he_copy != nullptr) {
      sge_free_hostent(he_copy);
   }

   std::string built_name = cl_com_hostname_from_address(addr, format);
   if (built_name.empty()) {
      DRETURN(ret);
   }

   DPRINTF_LAYER(COMMD_LAYER, "address does not resolve, name built from it: %s", built_name.c_str());

   if (he_copy != nullptr) {
      *he_copy = cl_com_make_hostent(built_name.c_str(), addr);
      if (*he_copy == nullptr) {
         DRETURN(CL_RETVAL_MALLOC);
      }
   }
   *unique_hostname = std::move(built_name);

   DRETURN(CL_RETVAL_OK);
}


#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write a resolver result to the log
 * @param hostent_p the result
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for nullptr or a result without address
 */
int cl_com_print_host_info(const cl_com_hostent_t *hostent_p) {
   if (hostent_p == nullptr || hostent_p->addresses.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", cl_get_error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   DPRINTF_LAYER(COMMD_LAYER, "official name of host : %s", hostent_p->name.c_str());
   for (const std::string &alias : hostent_p->aliases) {
      DPRINTF_LAYER(COMMD_LAYER, "alias                 : %s", alias.c_str());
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
         DPRINTF_LAYER(COMMD_LAYER, "no free connection");
         return CL_RETVAL_PARAMS;
      }
      /* create local endpoint */
      connection->local.reset(cl_com_dup_endpoint(local_endpoint));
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
         connection->local.reset();
         /* reset service handler flag */
         connection->service_handler_flag = CL_COM_SERVICE_UNDEFINED;
      }
      return retval;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         DPRINTF_LAYER(COMMD_LAYER, "connection service handler flag not set");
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
         (*new_connection)->local.reset(cl_com_dup_endpoint(connection->local.get()));

         if ((*new_connection)->local == nullptr) {
            cl_com_close_connection(new_connection);
            retval = CL_RETVAL_MALLOC;
         }
      }

      return retval;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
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
         if (handle->do_shutdown.load(std::memory_order_acquire) != 0 || handle->max_connection_count_reached) {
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
   }

   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Release the `poll()` arrays
 * @param poll_handle the arrays
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_free_poll_array(cl_com_poll_t *poll_handle) {
   if (poll_handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   poll_handle->poll_array.reset();
   poll_handle->poll_con.reset();
   poll_handle->poll_fd_count = 0;
   DPRINTF_LAYER(COMMD_LAYER, "Freed poll_handle");
   return CL_RETVAL_OK;
}

/** @brief (Re)allocate the `poll()` arrays for this many entries, the contents are not kept
 * @param poll_handle the arrays
 * @param nr_of_malloced_connections how many entries are needed
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_malloc_poll_array(cl_com_poll_t *poll_handle, unsigned long nr_of_malloced_connections) {
   if (poll_handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   cl_com_free_poll_array(poll_handle);

   // not initialised, as before; out of memory terminates the process (CS-3105)
   poll_handle->poll_array = std::make_unique_for_overwrite<struct pollfd[]>(nr_of_malloced_connections);
   poll_handle->poll_con = std::make_unique_for_overwrite<cl_com_connection_t *[]>(nr_of_malloced_connections);

   poll_handle->poll_fd_count = nr_of_malloced_connections;
   DPRINTF_LAYER(COMMD_LAYER, "nr of file descriptors fitting into the poll_array: %d",
                 (int) poll_handle->poll_fd_count);
   return CL_RETVAL_OK;
}

/** @brief Carry an accepted connection through its connect handshake
 *
 * Follows #cl_com_connection_complete_accept: reads the GMSH and the CM of the client, resolves and checks the
 * client's endpoint, enters a unique endpoint into the index of the connection list and sends the CRM.
 * With a timeout of 0 the function returns after one read try, and the caller calls it again. The caller holds
 * the lock of the connection list.
 *
 * On the client side it sends the CM and reads the CRM. Only a CRM that admits the connection and names the local
 * host hands over the component id and the parameters (CS-3462); a refusing CRM, one without `<rdata>` (CS-3461)
 * or a host mismatch leaves the connection #CL_CLOSING and still returns #CL_RETVAL_OK. Each of them pushes an
 * application error: the denial of the service, #CL_RETVAL_CONNECT_ERROR for a missing `<rdata>`, and
 * #CL_RETVAL_LOCAL_HOSTNAME_ERROR with both host names for a mismatch (CS-3470).
 *
 * @param connection_list the handle's connections
 * @param connection_list_lock the caller's guard of @p connection_list, which holds it
 * @param connection the connection being completed, a member of @p connection_list
 * @param timeout when to give up
 * @param select_mode what the connection was polled for
 * @return #CL_RETVAL_OK when the connection is connected, or on the client side when a CRM refused it (see above),
 *         #CL_RETVAL_UNCOMPLETE_READ while waiting for client data,
 *         #CL_RETVAL_UNCOMPLETE_WRITE when not all data could be sent, #CL_RETVAL_MALLOC if the copy of the connect
 *         message for the debug clients cannot be allocated (the caller closes the connection), else a `CL_RETVAL_*`
 *         code
 */
int cl_com_connection_complete_request(ocs::comm::ConnectionList &connection_list,
                                       const ocs::comm::ConnectionList::Lock &connection_list_lock,
                                       cl_com_connection_t *connection, long timeout, cl_select_method_t select_mode) {
   struct timeval now;
   int retval = CL_RETVAL_OK;
   std::unique_ptr<cl_com_CM_t> cm_message;
   std::unique_ptr<cl_com_CRM_t> crm_message;
   std::string unique_host;
   struct in_addr tmp_addr;
   int do_read_select = 0;
   int do_write_select = 0;
   std::string error_text;

   unsigned long data_read = 0;
   unsigned long data_to_read;
   unsigned long data_written = 0;
   int connect_port = -1;


   if (connection == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no connection");
      return CL_RETVAL_PARAMS;
   }
   if (connection->connection_state != CL_CONNECTING) {
      DPRINTF_LAYER(COMMD_LAYER, "connection state is not connecting");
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
         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_INIT");
         if (connection->remote != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "connection is not free");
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
         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_GMSH");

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
         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_CM");

         /* calculate (rest) data size to read = data length - stream buff position */

         data_to_read = connection->read_gmsh_header->dl -
                        (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
#if CL_DO_COMMUNICATION_DEBUG
         DPRINTF_LAYER(COMMD_LAYER, "data to read= %d", (int)data_to_read);
#endif

         if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            DPRINTF_LAYER(COMMD_LAYER, "stream buffer to small");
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
                                  connection->read_gmsh_header->dl, cm_message);
         if (retval != CL_RETVAL_OK) {
            cm_message.reset();
            return retval;
         }

         connection->data_read_buffer_processed =
                 connection->data_read_buffer_processed + connection->read_gmsh_header->dl;

         /* resolve hostnames */
         connection->crm_state = CL_CRM_CS_UNDEFINED;

         if ((retval = cl_com_cached_gethostbyname(cm_message->dst->comp_host.c_str(), &unique_host, &tmp_addr, nullptr,
                                                   nullptr)) !=
             CL_RETVAL_OK) {
            ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_DESTINATION_HOST_S,
                                     cm_message->dst->comp_host.c_str());
            cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text.c_str());
            unique_host = "(HOST_NOT_RESOLVABLE)";
         }

         if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
             cl_com_compare_hosts(cm_message->dst->comp_host.c_str(), unique_host.c_str()) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "hostname resolve error (destination):");
            DPRINTF_LAYER(COMMD_LAYER, "remote host name from connect message: %s", cm_message->dst->comp_host.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "local resolving of remote host name  : %s", unique_host.c_str());

            if (!unique_host.empty()) {
               ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_DESTINATION_HOSTNAME_X_NOT_Y_SS,
                                        cm_message->dst->comp_host.c_str(), unique_host.c_str());
            } else {
               error_text = MSG_CL_TCP_FW_EMPTY_DESTINATION_HOST;
            }
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


            /* deny access to connected client */
            connection->crm_state = CL_CRM_CS_DENIED;

            /* overwrite the last error */
            if (!unique_host.empty()) {
               connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE2_SS,
                                                             cm_message->dst->comp_host.c_str(), unique_host.c_str());
            } else {
               connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE2_SS, "", "");
            }
         }
         connection->client_dst.reset(cl_com_create_endpoint(unique_host.c_str(), cm_message->dst->comp_name.c_str(),
                                                             cm_message->dst->comp_id, &tmp_addr));

         if (cm_message->rdata) {
            if ((retval = cl_com_cached_gethostbyname(cm_message->rdata->comp_host.c_str(), &unique_host, &tmp_addr,
                                                      nullptr,
                                                      nullptr)) != CL_RETVAL_OK) {
               ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_RDATA_HOST_S,
                                        cm_message->rdata->comp_host.c_str());
               cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text.c_str());
               unique_host = "(HOST_NOT_RESOLVABLE)";
            }
            connection->remote.reset(cl_com_create_endpoint(unique_host.c_str(),
                                                            cm_message->rdata->comp_name.c_str(),
                                                            cm_message->rdata->comp_id,
                                                            &tmp_addr));

            if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
                cl_com_compare_hosts(cm_message->rdata->comp_host.c_str(), unique_host.c_str()) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "hostname resolve error (rdata):");
               DPRINTF_LAYER(COMMD_LAYER, "remote host name from connect message: %s",
                             cm_message->rdata->comp_host.c_str());
               DPRINTF_LAYER(COMMD_LAYER, "local resolving of remote host name  : %s", unique_host.c_str());

               if (!unique_host.empty()) {
                  ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_RDATA_HOSTNAME_X_NOT_Y_SS,
                                           cm_message->rdata->comp_host.c_str(), unique_host.c_str());
               } else {
                  error_text = MSG_CL_TCP_FW_EMPTY_RDATA_HOST;
               }
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


               /* deny access to connected client */
               connection->crm_state = CL_CRM_CS_DENIED;

               /* overwrite the last error */
               if (!unique_host.empty()) {
                  connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE3_SS,
                                                                cm_message->rdata->comp_host.c_str(),
                                                                unique_host.c_str());
               } else {
                  connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE3_SS, "", "");
               }
            }
         }

         connection->data_flow_type = cm_message->ct;
         connection->data_format_type = cm_message->df;
         connection->auto_close_type = cm_message->ac;
         switch (connection->auto_close_type) {
            case CL_CM_AC_ENABLED:
               DPRINTF_LAYER(COMMD_LAYER, "client's auto close mode is enabled");
               break;
            case CL_CM_AC_DISABLED:
               DPRINTF_LAYER(COMMD_LAYER, "client's auto close mode is disabled");
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, "unexpeced auto close mode request from client");
         }

         if (connection->data_read_buffer_pos != connection->data_read_buffer_processed) {
            unsigned long unexpected = connection->data_read_buffer_pos - connection->data_read_buffer_processed;
            DPRINTF_LAYER(COMMD_LAYER, "recevied more or less than expected: %d", (int) unexpected);
         }

         if (connection->remote == nullptr) {
            connection->client_dst.reset();
            cm_message.reset();
            return CL_RETVAL_MALLOC;
         }

         if (connection->client_dst == nullptr) {
            connection->remote.reset();
            cm_message.reset();
            return CL_RETVAL_MALLOC;
         }

         if ((retval = cl_com_connection_get_connect_port(connection, &connect_port)) != CL_RETVAL_OK) {
            connection->remote.reset();
            cm_message.reset();
            return retval;
         }
         if (connect_port != 0) {
            DPRINTF_LAYER(COMMD_LAYER, "unexpected error: connect port should be still 0 here");
         } else if ((retval = cl_com_connection_set_connect_port(connection, (int) cm_message->port)) != CL_RETVAL_OK) {
            connection->remote.reset();
            cm_message.reset();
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

         cm_message.reset();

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
             // an address that did not resolve is refused, as the nullptr name was before
             (connection->client_host_name.empty() ||
              ocs_compare_hosts(connection->remote->comp_host, connection->client_host_name) != CL_RETVAL_OK)) {
            DPRINTF_LAYER(COMMD_LAYER, "hostname address resolving error (IP based)");
            DPRINTF_LAYER(COMMD_LAYER, "hostname from address resolving: %s", connection->client_host_name.c_str());
            DPRINTF_LAYER(COMMD_LAYER, "resolved hostname from client: %s", connection->remote->comp_host.c_str());

            if (!connection->client_host_name.empty()) {
               ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_IP_ADDRESS_RESOLVING_X_NOT_Y_SSS,
                                        connection->client_host_name.c_str(),
                                        cl_com_connection_get_ip(connection).c_str(),
                                        connection->remote->comp_host.c_str());
            } else {
               ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_CLIENT_IP_S,
                                        cl_com_connection_get_ip(connection).c_str());
            }
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


            /* deny access to connected client */
            connection->crm_state = CL_CRM_CS_DENIED;

            /* overwrite the last error */
            {
               if (!connection->client_host_name.empty()) {
                  connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                                                                cl_com_connection_get_ip(connection).c_str(),
                                                                connection->client_host_name.c_str(),
                                                                connection->remote->comp_host.c_str());
               } else {
                  connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                                                                cl_com_connection_get_ip(connection).c_str(), "", "");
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
               connection->remote->hash_id = cl_create_endpoint_string(*connection->remote);
               while (connection_list.find(connection_list_lock, *connection->remote) != nullptr) {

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
                  connection->remote->hash_id = cl_create_endpoint_string(*connection->remote);
                  counter++;
               }
               DPRINTF_LAYER(COMMD_LAYER, "client got auto client id: %d", (int) connection->remote->comp_id);

               /* always increment client id */
               if (handle->next_free_client_id >= CL_DEFINE_MAX_MESSAGE_ID) {
                  handle->next_free_client_id = 1;
               } else {
                  handle->next_free_client_id = handle->next_free_client_id + 1;
               }
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "handle of connection is not set");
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
         std::string params;
         const char *connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK;
         const char *connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK;
         unsigned long connect_response_message_size = 0;
         unsigned long gmsh_message_size = 0;

         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_INIT_CRM");

         if (connection->crm_state == CL_CRM_CS_DENIED) {
            if (connection->crm_state_error.empty()) {
               connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_HOSTNAME_RESOLVING_ERROR;
            } else {
               connection_status_text = connection->crm_state_error.c_str();
            }
            connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;
            DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
         }

         if (connection->crm_state == CL_CRM_CS_UNDEFINED) {
            connection->crm_state = CL_CRM_CS_CONNECTED;  /* if is ok, this is ok */

            if (connection->local->comp_name != connection->client_dst->comp_name ||
                connection->local->comp_id != connection->client_dst->comp_id) {

               ocs::uti::sprintf_assign(error_text,
                                        MSG_CL_TCP_FW_ENDPOINT_X_DOESNT_MATCH_Y_SSUSSU,
                                        connection->local->comp_host.c_str(),
                                        connection->local->comp_name.c_str(),
                                        static_cast<uint32_t>(connection->local->comp_id),
                                        connection->client_dst->comp_host.c_str(),
                                        connection->client_dst->comp_name.c_str(),
                                        static_cast<uint32_t>(connection->client_dst->comp_id));

               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, error_text.c_str());

               connection->crm_state = CL_CRM_CS_DENIED;
               connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

               /* overwrite the last error */
               connection->crm_state_error = error_text;
               connection_status_text = connection->crm_state_error.c_str();
            }
         }

         /* the application may refuse the endpoint for now, e.g. qmaster while it is still starting up (CS-3522);
          * checked before the endpoint is indexed, so a refused client leaves nothing behind. The condition is
          * "service not ready", so the client can tell this transient refusal from a denial and retry. */
         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            if (cl_app_admission_func_t admission_func = cl_com_get_admission_func(); admission_func != nullptr) {
               std::string refusal_text;
               if (!admission_func(connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                                   connection->remote->comp_id, &refusal_text)) {
                  DPRINTF_LAYER(COMMD_LAYER, "application refuses endpoint for now: %s", refusal_text.c_str());
                  connection->crm_state = CL_CRM_CS_NOT_READY;
                  connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_READY;
                  connection->crm_state_error = std::move(refusal_text);
                  connection_status_text = connection->crm_state_error.c_str();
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
               if (cl_com_connection_t *tmp_con = connection_list.find(connection_list_lock, *connection->remote);
                   tmp_con != nullptr) {
                  /* endpoint is not unique, check already connected endpoint */
                  tmp_con->check_endpoint_flag = true;
                  /*
                   * delete the hash_id of the connection, otherwise the
                   * current one would not have a hash key anymore
                   */
                  if (connection->remote != nullptr) {
                     connection->remote->hash_id.clear();
                  }
                  ocs::uti::sprintf_assign(error_text,
                                           MSG_CL_TCP_FW_ENDPOINT_X_ALREADY_CONNECTED_SSU,
                                           connection->remote->comp_host.c_str(),
                                           connection->remote->comp_name.c_str(),
                                           static_cast<uint32_t>(connection->remote->comp_id));

                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, error_text.c_str());

                  connection->crm_state = CL_CRM_CS_ENDPOINT_NOT_UNIQUE; /* CL_CRM_CS_DENIED; */
                  connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_NOT_UNIQUE;

                  /* overwrite the last error */
                  connection->crm_state_error = error_text;
                  connection_status_text = connection->crm_state_error.c_str();
                  DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
               } else {
                  DPRINTF_LAYER(COMMD_LAYER, "new client is unique, add it to the index");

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
               DPRINTF_LAYER(COMMD_LAYER, "connection list has no handler");
            }
         }

         if (connection->crm_state == CL_CRM_CS_CONNECTED) {
            /*************************************
            * check new debug client             *
            *************************************/
            if (connection->data_flow_type == CL_CM_CT_STREAM) {
               DPRINTF_LAYER(COMMD_LAYER, "new STREAM connection");
               if (connection->remote->comp_name == CL_COM_DEBUG_CLIENT_NAME) {
                  int in_port = 0;
                  int ret = 0;
                  bool client_ok = true;
                  if ((ret = cl_com_connection_get_client_socket_in_port(connection, &in_port)) != CL_RETVAL_OK) {
                     DPRINTF_LAYER(COMMD_LAYER, "could not get client in socket connect port: %s",
                                   cl_get_error_text(ret));
                  }
                  DPRINTF_LAYER(COMMD_LAYER, "new debug client connection from port %d", in_port);

                  /* check debug client reserved port */
                  if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
                     DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from a reserved port");
                     client_ok = false;
                     ocs::uti::sprintf_assign(error_text,
                                              MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                                              connection->remote->comp_host.c_str(),
                                              connection->remote->comp_name.c_str(),
                                              static_cast<uint32_t>(connection->remote->comp_id));

                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION,
                                                       error_text.c_str());

                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

                     /* overwrite the last error */
                     connection->crm_state_error = error_text;
                     connection_status_text = connection->crm_state_error.c_str();
                     DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));

                  }

                  /* check debug client host name */
                  if (cl_com_compare_hosts(connection->remote->comp_host.c_str(),
                                           connection->local->comp_host.c_str()) !=
                      CL_RETVAL_OK) {
                     DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from local host");
                     client_ok = false;

                     ocs::uti::sprintf_assign(error_text,
                                              MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_LOCAL_HOST_SSUS,
                                              connection->remote->comp_host.c_str(),
                                              connection->remote->comp_name.c_str(),
                                              static_cast<uint32_t>(connection->remote->comp_id),
                                              connection->local->comp_host.c_str());

                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_LOCAL_HOST_CONNECTION,
                                                       error_text.c_str());

                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;

                     /* overwrite the last error */
                     connection->crm_state_error = error_text;
                     connection_status_text = connection->crm_state_error.c_str();
                     DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
                  }

                  if (client_ok) {
                     cl_com_handle_t *handler = nullptr;

                     /* enable debug message creation in handler */
                     /* this is switched off automatically in cl_commlib_handle_debug_clients() */
                     handler = connection->handler;
                     if (handler != nullptr) {
                        DPRINTF_LAYER(COMMD_LAYER, "enable debug client message creation");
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
                     DPRINTF_LAYER(COMMD_LAYER, "could not get client in socket connect port: %s",
                                   cl_get_error_text(ret));
                  }
                  if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
                     DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from a reserved port");
                     DPRINTF_LAYER(COMMD_LAYER, "client port = %d", in_port);

                     ocs::uti::sprintf_assign(error_text,
                                              MSG_CL_TCP_FW_STANDARD_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                                              connection->remote->comp_host.c_str(),
                                              connection->remote->comp_name.c_str(),
                                              static_cast<uint32_t>(connection->remote->comp_id));
                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION,
                                                       error_text.c_str());
                     connection->crm_state = CL_CRM_CS_DENIED;
                     connection_status = CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED;
                     /* overwrite the last error */
                     connection->crm_state_error = error_text;
                     connection_status_text = connection->crm_state_error.c_str();
                     DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
                  }
               }
            }
         }

         {
            std::string tmp_str;
            const int tmp_retval = cl_com_get_parameter_list_string(&tmp_str);
            if (tmp_retval != CL_RETVAL_OK) {
               return tmp_retval;
            }
            cl_com_transformString2XML(tmp_str.c_str(), &params);
         }

         connect_response_message_size = CL_CONNECT_RESPONSE_MESSAGE_SIZE;
         connect_response_message_size += strlen(connection_status);
         connect_response_message_size += strlen(connection_status_text);

         connect_response_message_size += connection->remote->comp_host.size();
         connect_response_message_size += connection->remote->comp_name.size();
         connect_response_message_size += cl_util_get_ulong_number_length(connection->remote->comp_id);

         connect_response_message_size += params.size();

         gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_response_message_size);

         if (connection->data_buffer_size < (gmsh_message_size + connect_response_message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         // the sizes were checked against data_buffer_size above, so nothing is cut
         snprintf((char *) connection->data_write_buffer.get(), connection->data_buffer_size, CL_GMSH_MESSAGE,
                  connect_response_message_size);

         snprintf((char *) &((connection->data_write_buffer.get())[gmsh_message_size]),
                  connection->data_buffer_size - gmsh_message_size, CL_CONNECT_RESPONSE_MESSAGE,
                  CL_CONNECT_RESPONSE_MESSAGE_VERSION,
                  connection_status,
                  connection_status_text,
                  connection->remote->comp_host.c_str(),
                  connection->remote->comp_name.c_str(),
                  connection->remote->comp_id,
                  params.c_str());
         connection->data_write_buffer_pos = 0;
         connection->data_write_buffer_processed = 0;
         connection->data_write_buffer_to_send = gmsh_message_size + connect_response_message_size;
         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + timeout;
         connection->data_write_flag = CL_COM_DATA_READY;
         connection->connection_sub_state = CL_COM_READ_SEND_CRM;
      }
   }

   if (do_write_select) {
      if (connection->connection_sub_state == CL_COM_READ_SEND_CRM) {
         DPRINTF_LAYER(COMMD_LAYER, "state is CL_COM_READ_SEND_CRM");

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
            DPRINTF_LAYER(COMMD_LAYER, "access to client denied");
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

         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_INIT");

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

         connect_message_size += connection->local->comp_host.size();
         connect_message_size += connection->local->comp_name.size();
         connect_message_size += cl_util_get_ulong_number_length(connection->local->comp_id);

         connect_message_size += connection->remote->comp_host.size();
         connect_message_size += connection->remote->comp_name.size();
         connect_message_size += cl_util_get_ulong_number_length(connection->remote->comp_id);

         gmsh_message_size = CL_GMSH_MESSAGE_SIZE + cl_util_get_ulong_number_length(connect_message_size);

         if (connection->data_buffer_size < (connect_message_size + gmsh_message_size + 1)) {
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }
         snprintf((char *) connection->data_write_buffer.get(), connection->data_buffer_size, CL_GMSH_MESSAGE,
                  connect_message_size);
         snprintf((char *) &((connection->data_write_buffer.get())[gmsh_message_size]),
                  connection->data_buffer_size - gmsh_message_size, CL_CONNECT_MESSAGE,
                  CL_CONNECT_MESSAGE_VERSION,
                  format_type,
                  flow_type,
                  connection->remote->comp_host.c_str(),
                  connection->remote->comp_name.c_str(),
                  connection->remote->comp_id,
                  connection->local->comp_host.c_str(),
                  connection->local->comp_name.c_str(),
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
         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_CM");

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
         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_READ_GMSH");

         /* read in GMSH header (General Message Size Header)*/
         retval = cl_com_read_GMSH(connection, &data_read);

         if (retval != CL_RETVAL_OK) {
            return retval;
         }
         connection->connection_sub_state = CL_COM_SEND_READ_CRM;
      }

      if (connection->connection_sub_state == CL_COM_SEND_READ_CRM) {
         cl_com_handle_t *handler = nullptr;

         DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_READ_CRM");
         DPRINTF_LAYER(COMMD_LAYER, "GMSH dl: %d", (int) connection->read_gmsh_header->dl);

         /* calculate (rest) data size to read = data length - stream buff position */
         data_to_read = connection->read_gmsh_header->dl -
                        (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
         DPRINTF_LAYER(COMMD_LAYER, "data to read= %d", (int) data_to_read);

         if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
            DPRINTF_LAYER(COMMD_LAYER, "stream buffer to small");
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
                                   connection->read_gmsh_header->dl, crm_message);
         if (retval != CL_RETVAL_OK) {
            crm_message.reset();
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
            DPRINTF_LAYER(COMMD_LAYER, "Connect Error: %d", crm_message->cs_condition);
            const char *const cs_text = crm_message->cs_text ? crm_message->cs_text->c_str() : nullptr;
            DPRINTF_LAYER(COMMD_LAYER, "error: %s", ocs::uti::or_null(cs_text));
            connection->connection_state = CL_CLOSING;  /* That was it */
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;

            switch (crm_message->cs_condition) {
               case CL_CRM_CS_DENIED:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, cs_text);
                  break;
               case CL_CRM_CS_ENDPOINT_NOT_UNIQUE:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, cs_text);
                  break;
               case CL_CRM_CS_NOT_READY:
                  /* transient, the application retries and reports it once it gives up (CS-3522). Recorded at
                   * the handle by the serial of this connection, before the connection and the messages queued on
                   * it are removed, so a sender whose message was queued on exactly this connection finds it, see
                   * cl_com_connection_refused_not_ready() */
                  if (cl_com_handle_t *refused_handle = connection->handler; refused_handle != nullptr) {
                     refused_handle->refused_not_ready.record(connection->serial, cs_text != nullptr ? cs_text : "");
                  }
                  cl_commlib_push_application_error(CL_LOG_INFO, CL_RETVAL_SERVICE_NOT_READY, cs_text);
                  break;
               default:
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_UNKNOWN, cs_text);
                  break;
            }
         }

         /* A CRM without <rdata> names no service: there is nothing to compare the host with and no component id to
          * take over, so the connection is refused (CS-3461). A denial was reported above already. */
         if (!crm_message->rdata) {
            DPRINTF_LAYER(COMMD_LAYER, "connect response message carries no rdata, closing the connection");
            if (connection->connection_state == CL_CONNECTED) {
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR,
                                                 "connect response message without rdata");
            }
            connection->connection_state = CL_CLOSING;
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
            connection->statistic->real_bytes_received =
                    connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
            crm_message.reset();
            return CL_RETVAL_OK;
         }

         DPRINTF_LAYER(COMMD_LAYER, "remote resolved component host name (local host) : %s",
                       crm_message->rdata->comp_host.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "local resolved component host name (local host) : %s",
                       connection->local->comp_host.c_str());

         connection->statistic->real_bytes_received =
                 connection->statistic->real_bytes_received + connection->data_read_buffer_pos;

         if (cl_com_compare_hosts(crm_message->rdata->comp_host.c_str(),
                                  connection->local->comp_host.c_str()) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "host names are not resolved equal");
            // reported like the other refusals of a CRM; a CRM that denied the connection was reported above (CS-3470)
            if (connection->connection_state == CL_CONNECTED) {
               ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_RESOLVED_LOCAL_HOSTNAME_X_NOT_Y_SS,
                                        crm_message->rdata->comp_host.c_str(), connection->local->comp_host.c_str());
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());
            }
            connection->connection_state = CL_CLOSING;  /* That was it */
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
         }

         /* Only a CRM that admits the connection hands over a component id and parameters; a refused connection, by
          * the service or by the host check above, leaves both as they were (CS-3462). */
         if (connection->connection_state != CL_CONNECTED) {
            crm_message.reset();
            return CL_RETVAL_OK;
         }

         if (connection->local->comp_id == 0) {
            connection->local->comp_id = crm_message->rdata->comp_id;
            DPRINTF_LAYER(COMMD_LAYER, "requested local component id from server is %d",
                          (int) connection->local->comp_id);
         }

         // here we fetch the parameter from crm_message,
         // parse it into tokens and
         // set the parameter list values
         if (crm_message->params && !crm_message->params->empty()) {
            for (const std::string_view token : ocs::uti::Tokens(*crm_message->params, ":")) {
               ocs::uti::Tokenizer sub_tokens{token, "="};
               const std::optional<std::string> name = sub_tokens.next_string();
               const std::optional<std::string> value = sub_tokens.next_string();
               const char *const name_str = name ? name->c_str() : nullptr;
               const char *const value_str = value ? value->c_str() : nullptr;
               DPRINTF_LAYER(COMMD_LAYER, "setting parameter, got from CRM: %s", ocs::uti::or_null(name_str));
               DPRINTF_LAYER(COMMD_LAYER, "setting value, got from CRM: %s", ocs::uti::or_null(value_str));
               cl_com_set_parameter_list_value(name_str, value_str);
            }
         }

         // The gdi_timeout parameter is deliberately not applied with cl_com_set_synchron_receive_timeout():
         // GDI applies it for each wait, also when it arrives during one, see ocs_gdi_receive_answer() (CS-3614);
         // applying it here would overwrite explicit settings, e.g. the timeout of 1 in sge_shepherd_ijs.cc.
         // Testsuite test issue_2372 tests "gdi_timeout" this way.

         crm_message.reset();
         DPRINTF_LAYER(COMMD_LAYER, "our local comp_id is: %d", (int) connection->local->comp_id);

         handler = connection->handler;
         if (handler != nullptr) {
            if (handler->local->comp_id == 0) {
               handler->local->comp_id = connection->local->comp_id;
               DPRINTF_LAYER(COMMD_LAYER, "setting handler comp_id to reported client id: %d",
                             (int) handler->local->comp_id);
               if (handler->service_provider) {
                  DPRINTF_LAYER(COMMD_LAYER, "setting service handle comp_id to reported client id: %d",
                                (int) connection->local->comp_id);
                  handler->service_handler->local->comp_id = connection->local->comp_id;
               }
            }
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "connection has no handler");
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
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection->connection_state != CL_ACCEPTING) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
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
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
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

