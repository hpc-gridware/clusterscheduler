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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/poll.h>

#include "uti/sge_hostname.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"

#include "comm/lists/cl_util.h"
#include "comm/cl_commlib.h"
#include "comm/cl_data_types.h"
#include "comm/cl_tcp_framework.h"
#include "comm/cl_ssl_framework.h"
#include "comm/cl_message_list.h"
#include "comm/cl_host_list.h"
#include "comm/cl_host_alias_list.h"
#include "comm/cl_connection_list.h"
#include "comm/cl_endpoint_list.h"
#include "comm/cl_communication.h"
#include "comm/msg_commlib.h"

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

#if defined(SECURE)
static bool cl_com_default_ssl_verify_func(cl_ssl_verify_mode_t mode, bool service_mode, const char *value) {
   switch (mode) {
      case CL_SSL_PEER_NAME: {
         CL_LOG(CL_LOG_INFO, "checking peer name");
         break;
      }
      case CL_SSL_USER_NAME: {
         CL_LOG(CL_LOG_INFO, "checking user name");
         break;
      }
   }
   if (service_mode) {
      CL_LOG(CL_LOG_INFO, "running in service mode");
   } else {
      CL_LOG(CL_LOG_INFO, "running in client mode");
   }
   if (value != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "compare value is:", value);
   } else {
      CL_LOG(CL_LOG_ERROR, "compare value is not set");
   }
   return true;
}
#endif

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

int cl_com_free_message(cl_com_message_t **message) {   /* CR check */
   if (message == nullptr || *message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((*message)->message_sirm != nullptr) {
      CL_LOG(CL_LOG_WARNING, "freeing sirm in message struct");
      cl_com_free_sirm_message(&((*message)->message_sirm));
   }
   if ((*message)->message != nullptr) {
      sge_free(&((*message)->message));
   }
   sge_free(message);
   return CL_RETVAL_OK;
}

/* WARNING: connection_list must be locked by caller */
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
      nr_of_connections = cl_raw_list_get_elem_count(handle->connection_list);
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
            cl_util_get_ascii_hex_buffer((unsigned char *) ms->message, ms->message_length, &xml_msg_buffer, nullptr);
            if (xml_msg_buffer != nullptr) {
               xml_data = xml_msg_buffer;
            }
         }
            break;
         default: {
            xml_msg_buffer = sge_malloc((ms->message_length + 1) * sizeof(char));
            if (xml_msg_buffer != nullptr) {
               memcpy(xml_msg_buffer, ms->message, ms->message_length);
               xml_msg_buffer[ms->message_length] = 0;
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

   dm_buffer = sge_malloc(sizeof(char) * dm_buffer_len);
   if (dm_buffer == nullptr) {
      ret_val = CL_RETVAL_MALLOC;
   } else {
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

      ret_val = cl_string_list_append_string(handle->debug_client_setup->dc_debug_list, dm_buffer, 1);

      sge_free(&dm_buffer);
   }
   if (xml_msg_buffer != nullptr) {
      sge_free(&xml_msg_buffer);
   }

   return ret_val;
}

int cl_com_create_debug_client_setup(cl_debug_client_setup_t **new_setup,
                                     cl_debug_client_t dc_mode,             /* debug_client_mode */
                                     bool dc_dump_flag,        /* flag for sending message data */
                                     int dc_app_log_level) {  /* application log level */

   int return_value = CL_RETVAL_OK;
   cl_debug_client_setup_t *tmp_setup = nullptr;

   if (new_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*new_setup != nullptr) {
      return CL_RETVAL_PARAMS;
   }
   tmp_setup = (cl_debug_client_setup_t *) sge_malloc(sizeof(cl_debug_client_setup_t));
   if (tmp_setup == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   tmp_setup->dc_debug_list = nullptr;
   if ((return_value = cl_string_list_setup(&(tmp_setup->dc_debug_list), "debug list")) != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "could not setup debug client information list:", cl_get_error_text(return_value));
      cl_com_free_debug_client_setup(&tmp_setup);
      return return_value;
   }

   /* set values */
   tmp_setup->dc_mode = dc_mode;
   tmp_setup->dc_dump_flag = dc_dump_flag;
   tmp_setup->dc_app_log_level = dc_app_log_level;

   *new_setup = tmp_setup;

   return CL_RETVAL_OK;
}

int cl_com_free_debug_client_setup(cl_debug_client_setup_t **dc_setup) {

   int ret_val = CL_RETVAL_OK;
   if (dc_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*dc_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ret_val = cl_string_list_cleanup(&((*dc_setup)->dc_debug_list));
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }


   sge_free(dc_setup);

   return ret_val;
}

#if defined(SECURE)
int cl_com_create_ssl_setup(cl_ssl_setup_t **new_setup,
                            cl_ssl_cert_mode_t ssl_cert_mode,
                            cl_ssl_method_t ssl_method,
                            const char *ssl_CA_cert_pem_file,
                            const char *ssl_CA_key_pem_file,
                            const char *ssl_cert_pem_file,
                            const char *ssl_key_pem_file,
                            const char *ssl_rand_file,
                            const char *ssl_reconnect_file,
                            const char *ssl_crl_file,
                            unsigned long ssl_refresh_time,
                            const char *ssl_password,
                            cl_ssl_verify_func_t ssl_verify_func) {

   cl_ssl_setup_t *tmp_setup = nullptr;

   if (new_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (*new_setup != nullptr) {
      CL_LOG(CL_LOG_ERROR, "setup configuration pointer is not nullptr");
      return CL_RETVAL_PARAMS;
   }

   switch (ssl_method) {
      case CL_SSL_v23:
         break;
      default:
         CL_LOG(CL_LOG_ERROR, "unsupported ssl method");
         return CL_RETVAL_PARAMS;
   }


   tmp_setup = (cl_ssl_setup_t *) sge_malloc(sizeof(cl_ssl_setup_t));
   if (tmp_setup == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   memset(tmp_setup, 0, sizeof(cl_ssl_setup_t));

   tmp_setup->ssl_cert_mode = ssl_cert_mode;
   tmp_setup->ssl_method = ssl_method;

   if (ssl_CA_cert_pem_file != nullptr) {
      tmp_setup->ssl_CA_cert_pem_file = strdup(ssl_CA_cert_pem_file);
      if (tmp_setup->ssl_CA_cert_pem_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "CA certificate file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }

   if (ssl_CA_key_pem_file != nullptr) {
      tmp_setup->ssl_CA_key_pem_file = strdup(ssl_CA_key_pem_file);
      if (tmp_setup->ssl_CA_key_pem_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   }

   if (ssl_cert_pem_file != nullptr) {
      tmp_setup->ssl_cert_pem_file = strdup(ssl_cert_pem_file);
      if (tmp_setup->ssl_cert_pem_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "certificates file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }


   if (ssl_key_pem_file != nullptr) {
      tmp_setup->ssl_key_pem_file = strdup(ssl_key_pem_file);
      if (tmp_setup->ssl_key_pem_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   } else {
      CL_LOG(CL_LOG_ERROR, "key file not set");
      cl_com_free_ssl_setup(&tmp_setup);
      return CL_RETVAL_PARAMS;
   }


   if (ssl_rand_file != nullptr) {
      tmp_setup->ssl_rand_file = strdup(ssl_rand_file);
      if (tmp_setup->ssl_rand_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   }

   if (ssl_reconnect_file != nullptr) {
      tmp_setup->ssl_reconnect_file = strdup(ssl_reconnect_file);
      if (tmp_setup->ssl_reconnect_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   }

   if (ssl_crl_file != nullptr) {
      tmp_setup->ssl_crl_file = strdup(ssl_crl_file);
      if (tmp_setup->ssl_crl_file == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   }

   tmp_setup->ssl_refresh_time = ssl_refresh_time;

   if (ssl_password != nullptr) {
      tmp_setup->ssl_password = strdup(ssl_password);
      if (tmp_setup->ssl_password == nullptr) {
         cl_com_free_ssl_setup(&tmp_setup);
         return CL_RETVAL_MALLOC;
      }
   }

   if (ssl_verify_func != nullptr) {
      tmp_setup->ssl_verify_func = ssl_verify_func;
   } else {
      CL_LOG(CL_LOG_WARNING, "no verify func set, doing no additional certificate checks");
      tmp_setup->ssl_verify_func = cl_com_default_ssl_verify_func;
   }

   *new_setup = tmp_setup;

   return CL_RETVAL_OK;
}
#endif

#if defined(OCS_WITH_OPENSSL)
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


   tmp_setup = (cl_ssl_setup_t *) sge_malloc(sizeof(cl_ssl_setup_t));
   if (tmp_setup == nullptr) {
      return CL_RETVAL_MALLOC;
   }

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

int cl_com_dup_ssl_setup(cl_ssl_setup_t **new_setup, cl_ssl_setup_t *source) {

   if (source == nullptr) {
      return CL_RETVAL_PARAMS;
   }

#if defined(SECURE)
   return cl_com_create_ssl_setup(new_setup,
                                  source->ssl_cert_mode,
                                  source->ssl_method,
                                  source->ssl_CA_cert_pem_file,
                                  source->ssl_CA_key_pem_file,
                                  source->ssl_cert_pem_file,
                                  source->ssl_key_pem_file,
                                  source->ssl_rand_file,
                                  source->ssl_reconnect_file,
                                  source->ssl_crl_file,
                                  source->ssl_refresh_time,
                                  source->ssl_password,
                                  source->ssl_verify_func);
#endif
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

int cl_com_free_ssl_setup(cl_ssl_setup_t **del_setup) {
   if (del_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (*del_setup == nullptr) {
      return CL_RETVAL_PARAMS;
   }

#if defined(SECURE)
   /* free structure members */
   if ((*del_setup)->ssl_CA_cert_pem_file != nullptr) {
      sge_free(&((*del_setup)->ssl_CA_cert_pem_file));
   }
   if ((*del_setup)->ssl_CA_key_pem_file != nullptr) {
      sge_free(&((*del_setup)->ssl_CA_key_pem_file));
   }
   if ((*del_setup)->ssl_cert_pem_file != nullptr) {
      sge_free(&((*del_setup)->ssl_cert_pem_file));
   }
   if ((*del_setup)->ssl_key_pem_file != nullptr) {
      sge_free(&((*del_setup)->ssl_key_pem_file));
   }
   if ((*del_setup)->ssl_rand_file != nullptr) {
      sge_free(&((*del_setup)->ssl_rand_file));
   }
   if ((*del_setup)->ssl_reconnect_file != nullptr) {
      sge_free(&((*del_setup)->ssl_reconnect_file));
   }

   if ((*del_setup)->ssl_crl_file != nullptr) {
      sge_free(&((*del_setup)->ssl_crl_file));
   }

   if ((*del_setup)->ssl_password != nullptr) {
      sge_free(&((*del_setup)->ssl_password));
   }
#endif

#if defined(OCS_WITH_OPENSSL)
   sge_free(&((*del_setup)->ssl_client_cert_file));
   sge_free(&((*del_setup)->ssl_server_cert_file));
   sge_free(&((*del_setup)->ssl_server_key_file));
#endif

   /* free structure itself */
   sge_free(del_setup);

   return CL_RETVAL_OK;
}

int
cl_com_setup_message(cl_com_message_t **message, cl_com_connection_t *connection, cl_byte_t *data, unsigned long size,
                     cl_xml_ack_type_t ack_type, unsigned long response_id, unsigned long tag) {

   int return_value = CL_RETVAL_OK;

   if (message == nullptr || *message != nullptr || connection == nullptr || data == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   return_value = cl_com_create_message(message);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }
   (*message)->message_state = CL_MS_INIT_SND;
   (*message)->message_df = CL_MIH_DF_BIN;
   (*message)->message_mat = ack_type;
   (*message)->message = data;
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
   (*message)->message_length = size;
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

int cl_com_create_message(cl_com_message_t **message) {
   if (message == nullptr || *message != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *message = (cl_com_message_t *) sge_malloc(sizeof(cl_com_message_t));
   if (*message == nullptr) {
      return CL_RETVAL_MALLOC;
   }
   memset(*message, 0, sizeof(cl_com_message_t));

   (*message)->message_state = CL_MS_UNDEFINED;
   (*message)->message_df = CL_MIH_DF_UNDEFINED;
   (*message)->message_mat = CL_MIH_MAT_UNDEFINED;
   return CL_RETVAL_OK;
}

int cl_com_create_connection(cl_com_connection_t **connection) {
   int ret_val;

   if (connection == nullptr || *connection != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *connection = (cl_com_connection_t *) sge_malloc(sizeof(cl_com_connection_t));
   if (*connection == nullptr) {
      return CL_RETVAL_MALLOC;
   }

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

   if ((*connection)->data_read_buffer == nullptr ||
       (*connection)->data_write_buffer == nullptr ||
       (*connection)->read_gmsh_header == nullptr ||
       (*connection)->statistic == nullptr) {
      cl_com_close_connection(connection);
      return CL_RETVAL_MALLOC;
   }

   (*connection)->read_gmsh_header->dl = 0;

   memset((*connection)->statistic, 0, sizeof(cl_com_con_statistic_t));
   gettimeofday(&((*connection)->statistic->last_update), nullptr);

   if ((ret_val = cl_message_list_setup(&((*connection)->received_message_list), "rcv messages")) != CL_RETVAL_OK) {
      cl_com_close_connection(connection);
      return ret_val;
   }

   if ((ret_val = cl_message_list_setup(&((*connection)->send_message_list), "snd messages")) != CL_RETVAL_OK) {
      cl_com_close_connection(connection);
      return ret_val;
   }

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
      CL_LOG_INT(CL_LOG_DEBUG,"elements in received_message_list:", (int)cl_raw_list_get_elem_count(connection->received_message_list));
      CL_LOG_INT(CL_LOG_DEBUG,"elements in send_message_list:", (int)cl_raw_list_get_elem_count(connection->send_message_list));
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
         case CL_CT_SSL: {
            cl_dump_ssl_private(connection);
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
      case CL_CT_SSL: {
         return cl_com_ssl_read_GMSH(connection, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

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
      case CL_CT_SSL:
         return "CL_CT_SSL";
      case CL_CT_UNDEFINED:
         return "CL_CT_UNDEFINED";
   }
   return "unexpected framework type";
}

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

void cl_com_ignore_timeouts(bool flag) {
   /*
    * ATTENTION: This function must be signal handler save!!!
    * DO NOT call functions which call lock functions !!!
    */
   cl_ingore_timeout = flag;
}

bool cl_com_get_ignore_timeouts_flag() {
   if (cl_ingore_timeout) {
      CL_LOG(CL_LOG_WARNING, "ignoring all communication timeouts");
   }
   return cl_ingore_timeout;
}



/****** cl_communication/cl_com_open_connection() ******************************
*  NAME
*     cl_com_open_connection() -- open a connection to a service handler
*
*  SYNOPSIS
*     int cl_com_open_connection(cl_com_connection_t* connection, const char*
*     comp_host, const char* comp_name, int comp_id, int timeout)
*
*  FUNCTION
*     This function is called to setup a connection to a service handler. The
*     connection object (cl_com_connection_t) must be initalized with a call
*     to cl_com_setup_xxx_connection (e.g. cl_com_setup_tcp_connection() for
*     a CL_CT_TCP connection which is using tcp/ip for transport)
*
*  INPUTS
*     cl_com_connection_t* connection - pointer to a connection object
*     const char* comp_host           - host of service
*     const char* comp_name           - component name of service
*     int comp_id                     - component id of service
*     int timeout                     - timeout for connection establishment
*
*  RESULT
*     int - CL_COMM_XXXX error value or CL_RETVAL_OK for no errors
*
*  SEE ALSO
*
*     cl_communication/cl_com_close_connection()
*     cl_communication/cl_com_setup_tcp_connection()
*******************************************************************************/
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
         case CL_CT_SSL: {
            connection->connection_type = CL_COM_SEND_RECEIVE;

            retval = cl_com_ssl_open_connection(connection, timeout);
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

/****** cl_communication/cl_com_close_connection() *****************************
*  NAME
*     cl_com_close_connection() -- cleanup a connection
*
*  SYNOPSIS
*     int cl_com_close_connection(cl_com_connection_t* connection)
*
*  FUNCTION
*     This wrapper function will call the correct cl_com_xxx_close_connection()
*     function for the selected framework. The called function must free
*     the memory for the connection->com_private pointer.
*
*  INPUTS
*     cl_com_connection_t* connection - pointer to a cl_com_connection_t
*                                       structure
*
*  RESULT
*     int - CL_RETVAL_XXXX error or CL_RETVAL_OK on success
*
*  SEE ALSO
*     cl_communication/cl_com_setup_tcp_connection()
*
*******************************************************************************/
/* connection_list must be locked */
int cl_com_close_connection(cl_com_connection_t **connection) {
   int retval = CL_RETVAL_OK;
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*connection != nullptr) {
      cl_message_list_elem_t *elem = nullptr;
      cl_message_list_elem_t *elem2 = nullptr;
      cl_com_message_t *message = nullptr;

      CL_LOG(CL_LOG_INFO, "CLOSING CONNECTION");
#if CL_DO_COMMUNICATION_DEBUG
      cl_dump_connection(*connection);
#endif

      /* rcv messages list */
      cl_raw_list_lock((*connection)->received_message_list);
      elem = cl_message_list_get_first_elem((*connection)->received_message_list);
      while (elem != nullptr) {
         elem2 = elem;
         elem = cl_message_list_get_next_elem(elem);
         message = elem2->message;
         if (message->message_state == CL_MS_READY) {
            CL_LOG(CL_LOG_ERROR, "unread message for this connection in received message list");
         } else {
            CL_LOG(CL_LOG_WARNING, "uncompled received message in received messages list");
            CL_LOG_INT(CL_LOG_WARNING, "message state:", message->message_state);
         }
         /* delete elem */
         CL_LOG(CL_LOG_ERROR, "deleting message");

         cl_raw_list_remove_elem((*connection)->received_message_list, elem2->raw_elem);
         sge_free(&elem2);
         cl_com_free_message(&message);
      }

      cl_raw_list_unlock((*connection)->received_message_list);
      cl_message_list_cleanup(&((*connection)->received_message_list));

      /* snd messages list */
      cl_raw_list_lock((*connection)->send_message_list);
      elem = cl_message_list_get_first_elem((*connection)->send_message_list);
      while (elem != nullptr) {
         elem2 = elem;
         elem = cl_message_list_get_next_elem(elem);
         message = elem2->message;
         CL_LOG(CL_LOG_ERROR, "unsent message for this connection in send message list");
         CL_LOG_INT(CL_LOG_WARNING, "message state:", message->message_state);

         /* delete elem */
         CL_LOG(CL_LOG_ERROR, "deleting message");
         cl_raw_list_remove_elem((*connection)->send_message_list, elem2->raw_elem);
         sge_free(&elem2);
         cl_com_free_message(&message);
      }
      cl_raw_list_unlock((*connection)->send_message_list);
      cl_message_list_cleanup(&((*connection)->send_message_list));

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
         case CL_CT_SSL: {
            retval = cl_com_ssl_close_connection(connection);
            break;
         }
         case CL_CT_UNDEFINED: {
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
      (*connection)->handler = nullptr;
      /* com_private is set to nullptr by cl_com_tcp_close_connection() or cl_com_ssl_close_connection() */
      sge_free(connection);
      return retval;
   } else {
      CL_LOG(CL_LOG_ERROR, "connection pointer is nullptr");
   }
   return CL_RETVAL_PARAMS;
}

int cl_com_connection_get_service_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_service_port(connection, port);
      }
      case CL_CT_SSL: {
         return cl_com_ssl_get_service_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

int cl_com_connection_get_client_socket_in_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_client_socket_in_port(connection, port);
      }
      case CL_CT_SSL: {
         return cl_com_ssl_get_client_socket_in_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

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
      case CL_CT_SSL: {
         ret_val = cl_com_ssl_get_fd(connection, fd);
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

int cl_com_connection_get_connect_port(cl_com_connection_t *connection, int *port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_get_connect_port(connection, port);
      }
      case CL_CT_SSL: {
         return cl_com_ssl_get_connect_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

int cl_com_connection_set_connect_port(cl_com_connection_t *connection, int port) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_set_connect_port(connection, port);
      }
      case CL_CT_SSL: {
         return cl_com_ssl_set_connect_port(connection, port);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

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
   hostent_p = (cl_com_hostent_t *) sge_malloc(sizeof(cl_com_hostent_t));
   if (hostent_p == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_MALLOC));
      if (do_free_host) {
         sge_free(&hostname);
      }
      return CL_RETVAL_MALLOC;          /* could not get memory */
   }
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
   hostent_p = (cl_com_hostent_t *) sge_malloc(sizeof(cl_com_hostent_t));
   if (hostent_p == nullptr) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_MALLOC));
      return CL_RETVAL_MALLOC;          /* could not get memory */
   }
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
                  if (*host_dest == nullptr) {
                     return CL_RETVAL_MALLOC;
                  }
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
                  if (*host_dest == nullptr) {
                     return CL_RETVAL_MALLOC;
                  }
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
               if (*host_dest == nullptr) {
                  return CL_RETVAL_MALLOC;
               }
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
 * @param hostname the name of the host
 * @param removed  if not nullptr, set to the number of removed entries
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS, CL_RETVAL_MALLOC or a locking error
 */
int cl_com_host_list_forget_host(const char *hostname, int *removed) {
   if (removed != nullptr) {
      *removed = 0;
   }
   if (hostname == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl_raw_list_t *host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      // no cache, nothing to forget
      return CL_RETVAL_OK;
   }

   int ret_val = cl_raw_list_lock(host_list);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   auto *ldata = (cl_host_list_data_t *) host_list->list_data;
   if (ldata == nullptr) {
      cl_raw_list_unlock(host_list);
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   char *wanted = nullptr;
   ret_val = cl_com_dup_host(&wanted, hostname, ldata->resolve_method, ldata->local_domain_name);
   if (ret_val != CL_RETVAL_OK || wanted == nullptr) {
      cl_raw_list_unlock(host_list);
      return ret_val != CL_RETVAL_OK ? ret_val : CL_RETVAL_MALLOC;
   }

   // first the entries of the name, and the addresses they hold
   std::vector<in_addr_t> addresses;
   for (cl_host_list_elem_t *elem = cl_host_list_get_first_elem(host_list); elem != nullptr;
        elem = cl_host_list_get_next_elem(elem)) {
      const cl_com_host_spec_t *spec = elem->host_spec;
      if (spec->in_addr != nullptr &&
          (cl_com_host_list_name_matches(spec->unresolved_name, wanted, ldata->resolve_method,
                                         ldata->local_domain_name) ||
           cl_com_host_list_name_matches(spec->resolved_name, wanted, ldata->resolve_method,
                                         ldata->local_domain_name))) {
         addresses.push_back(spec->in_addr->s_addr);
      }
   }

   // then remove every entry which holds the name or one of these addresses
   int count = 0;
   cl_host_list_elem_t *elem = cl_host_list_get_first_elem(host_list);
   while (elem != nullptr) {
      cl_host_list_elem_t *act_elem = elem;
      elem = cl_host_list_get_next_elem(elem);
      cl_com_host_spec_t *spec = act_elem->host_spec;

      bool forget = cl_com_host_list_name_matches(spec->unresolved_name, wanted,
                                                  ldata->resolve_method, ldata->local_domain_name) ||
                    cl_com_host_list_name_matches(spec->resolved_name, wanted,
                                                  ldata->resolve_method, ldata->local_domain_name);
      if (!forget && spec->in_addr != nullptr) {
         for (in_addr_t address : addresses) {
            if (address == spec->in_addr->s_addr) {
               forget = true;
               break;
            }
         }
      }
      if (!forget) {
         continue;
      }

      if (spec->unresolved_name != nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "removing host entry:", spec->unresolved_name);
         if (ldata->ht != nullptr) {
            sge_htable_delete(ldata->ht, spec->unresolved_name);
         }
      } else {
         CL_LOG_STR(CL_LOG_INFO, "removing address entry of host:",
                    spec->resolved_name != nullptr ? spec->resolved_name : "(unresolved)");
      }
      cl_raw_list_remove_elem(host_list, act_elem->raw_elem);
      cl_com_free_hostspec(&spec);
      sge_free(&act_elem);
      count++;
   }
   sge_free(&wanted);

   if (removed != nullptr) {
      *removed = count;
   }
   return cl_raw_list_unlock(host_list);
}

int cl_com_set_resolve_method(cl_host_resolve_method_t method, char *local_domain_name) {
   cl_raw_list_t *host_list = nullptr;
   cl_host_list_data_t *host_list_data = nullptr;

   if (local_domain_name == nullptr && method == CL_LONG) {
      CL_LOG(CL_LOG_WARNING, "can't compare short host names without default domain when method is CL_LONG");
   }
   host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      CL_LOG(CL_LOG_WARNING, "communication library setup error");
      return CL_RETVAL_PARAMS;
   }
   cl_raw_list_lock(host_list);
   host_list_data = cl_host_list_get_data(host_list);
   if (host_list_data == nullptr) {
      CL_LOG(CL_LOG_ERROR, "communication library setup error for hostlist");
      cl_raw_list_unlock(host_list);
      return CL_RETVAL_RESOLVING_SETUP_ERROR;
   }

   if (local_domain_name != nullptr) {
      char *new_domain = strdup(local_domain_name);
      if (new_domain == nullptr) {
         cl_raw_list_unlock(host_list);
         return CL_RETVAL_MALLOC;
      }
      /* free old local domain */
      if (host_list_data->local_domain_name != nullptr) {
         sge_free(&(host_list_data->local_domain_name));
      }
      host_list_data->local_domain_name = new_domain;
   } else {
      /* free old local domain */
      if (host_list_data->local_domain_name != nullptr) {
         sge_free(&(host_list_data->local_domain_name));
      }
   }

   if (host_list_data->local_domain_name != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "using local domain name:", host_list_data->local_domain_name);
   } else {
      CL_LOG(CL_LOG_INFO, "no local domain specified");
   }

   host_list_data->resolve_method = method;
   switch (host_list_data->resolve_method) {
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
   cl_raw_list_unlock(host_list);
   return CL_RETVAL_OK;
}

int cl_com_compare_hosts(const char *host1, const char *host2) {
#define CL_COM_COMPARE_HOSTS_STATIC_BUFFER_SIZE 512

   int retval = CL_RETVAL_UNKNOWN;
   char *malloc_hostbuf1 = nullptr;
   char *malloc_hostbuf2 = nullptr;
   char *hostbuf1 = nullptr;
   char *hostbuf2 = nullptr;
   cl_raw_list_t *host_list = nullptr;
   cl_host_list_data_t *host_list_data = nullptr;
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
   cl_raw_list_lock(host_list);
   host_list_data = cl_host_list_get_data(host_list);
   if (host_list_data == nullptr) {
      cl_raw_list_unlock(host_list);
      CL_LOG(CL_LOG_ERROR, "communication library setup error for hostlist");
      return CL_RETVAL_RESOLVING_SETUP_ERROR;
   }

   resolve_method = host_list_data->resolve_method;
   if (host_list_data->local_domain_name != nullptr) {
      local_domain_name = strdup(host_list_data->local_domain_name);
      if (local_domain_name == nullptr) {
         cl_raw_list_unlock(host_list);
         return CL_RETVAL_MALLOC;
      }
      domain_length = strlen(local_domain_name);
   }
   cl_raw_list_unlock(host_list);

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

static bool cl_com_is_ip_address_string(const char *resolve_hostname, struct in_addr *addr) {

   if (resolve_hostname == nullptr || addr == nullptr) {
      CL_LOG(CL_LOG_ERROR, "got nullptr pointer for hostname parameter");
      return false;
   }

   addr->s_addr = inet_addr(resolve_hostname);

   if (addr->s_addr == (in_addr_t)-1) {
      int v1 = 0;
      int v2 = 0;
      int v3 = 0;
      int v4 = 0;

      /* check if it is not the host address 255.255.255.255 */
      sscanf(resolve_hostname, "%d.%d.%d.%d", &v1, &v2, &v3, &v4);
      if (v1 == 255 &&
          v2 == 255 &&
          v3 == 255 &&
          v4 == 255) {
         CL_LOG(CL_LOG_WARNING, "got ip address 255.255.255.255 as host name!");
         return true;
      }
      return false;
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

/** @brief Resolve a host name, through the cache
 *
 * Resolution is on the path of every connection, so both successes and failures are cached. The host list is
 * locked while the cache is searched and again while a newly resolved entry is appended; the name service is
 * called without the lock. Under the second lock the cache is searched again, and an entry another thread added
 * meanwhile is used instead of adding the name twice (CS-3347). When the host list cannot be locked, the lock
 * error is returned and the cache is unchanged. On an error nothing is returned in @p he_copy.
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
   cl_host_list_elem_t *elem = nullptr;
   cl_com_host_spec_t *elem_host = nullptr;
   cl_host_list_data_t *ldata = nullptr;
   cl_raw_list_t *hostlist = nullptr;
   int function_return = CL_RETVAL_GETHOSTNAME_ERROR;
   int ret_val = CL_RETVAL_OK;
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
   if ((help = cl_com_get_unresolvable_hosts()) != nullptr) {
      if (strstr(help, unresolved_host) != nullptr) {
         CL_LOG_STR(CL_LOG_WARNING, "host is in not resolvable host list:", unresolved_host);
         return CL_RETVAL_GETHOSTNAME_ERROR;
      }
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_RESOLVE, use the hostname as
    * the unique hostname and return success. */
   if ((help = cl_com_get_resolvable_hosts()) != nullptr) {
      if (strstr(help, unresolved_host) != nullptr) {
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

   if (hostlist->list_data == nullptr) {
      CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
      return CL_RETVAL_PARAMS;
   }
   ldata = (cl_host_list_data_t *) hostlist->list_data;

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || ldata->alias_file_changed != 0) {
      cl_com_host_list_refresh(hostlist);
   }


#if 0
   /* CR:
    *
    * enable this code for 1:1 mapping or for virtual host mapping
    * (e.g. my_virtual_hostname real_host_name in alias file )
    *
    * DO NOT FORGET TO ALSO ENABLE CODE IN cl_host_alias_list_append_host()
    */

   if ( cl_host_alias_list_get_local_resolved_name(ldata->host_alias_list,unresolved_host, &alias_name) == CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_INFO,"unresolved host name is aliased to", alias_name);
   }
#endif

   /* Try to find unresolved hostname in hostlist */
   if (const int lock_result = cl_raw_list_lock(hostlist); lock_result != CL_RETVAL_OK) {
      sge_free(&alias_name);
      return lock_result;
   }

   elem = cl_host_list_get_elem_host(hostlist, unresolved_host);
   if (elem == nullptr && alias_name != nullptr) {
      elem = cl_host_list_get_elem_host(hostlist, alias_name);
   }

   if (elem != nullptr) {
      elem_host = elem->host_spec;

      if (alias_name != nullptr) {
         sge_free(&alias_name);
      }
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_DEBUG,"found host in cache, unresolved name:", unresolved_host );
#endif
      if (elem_host->resolved_name == nullptr) {
         cl_raw_list_unlock(hostlist);
         return CL_RETVAL_GETHOSTNAME_ERROR;
      }

      if (copy_addr != nullptr && elem_host->hostent != nullptr) {
         memcpy((char *) copy_addr, elem_host->hostent->he->h_addr, sizeof(struct in_addr));
      }
      *unique_hostname = strdup(elem_host->resolved_name);
      if (he_copy != nullptr && elem_host->hostent != nullptr) {
         *he_copy = sge_copy_hostent(elem_host->hostent->he);
      }
      cl_raw_list_unlock(hostlist);

      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   } else {
      /* resolve the host and add the host to cache */
      int retval = CL_RETVAL_OK;
      struct timeval now;
      cl_com_hostent_t *hostent = nullptr;
      cl_com_host_spec_t *hostspec = nullptr;

      if (alias_name == nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "NOT found in cache, unresolved name:", unresolved_host);
      } else {
         CL_LOG_STR(CL_LOG_INFO, "NOT found in cache, aliased name:", alias_name);
      }
      cl_raw_list_unlock(hostlist);

      hostspec = (cl_com_host_spec_t *) sge_malloc(sizeof(cl_com_host_spec_t));
      if (hostspec == nullptr) {
         return CL_RETVAL_MALLOC;
      }

      hostspec->in_addr = nullptr;
      hostspec->resolved_name = nullptr;
      if (alias_name == nullptr) {
         hostspec->unresolved_name = strdup(unresolved_host);
      } else {
         hostspec->unresolved_name = alias_name;  /* to not free alias_name !!! */
         alias_name = nullptr;
      }
      if (hostspec->unresolved_name == nullptr) {
         cl_com_free_hostspec(&hostspec);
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
            cl_com_free_hostspec(&hostspec);
            return CL_RETVAL_MALLOC;
         }
         hostspec->in_addr = (struct in_addr *) sge_malloc(sizeof(struct in_addr));
         if (hostspec->in_addr == nullptr) {
            cl_com_free_hostspec(&hostspec);
            return CL_RETVAL_MALLOC;
         }
         memcpy(hostspec->in_addr, hostspec->hostent->he->h_addr, sizeof(struct in_addr));
      } else {
         hostspec->resolved_name = nullptr;
      }

      if (const int lock_result = cl_raw_list_lock(hostlist); lock_result != CL_RETVAL_OK) {
         cl_com_free_hostspec(&hostspec);
         return lock_result;
      }

      /*
       * The name was resolved without the lock, so another thread may have added it in the meantime. Then its
       * entry is used, and the own result is dropped: adding the name a second time would leave two entries,
       * and the hash table would find only the second one (CS-3347).
       */
      if (const cl_host_list_elem_t *other = cl_host_list_get_elem_host(hostlist, hostspec->unresolved_name);
          other != nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "another thread added the host to the cache meanwhile:", hostspec->unresolved_name);
         cl_com_free_hostspec(&hostspec);
         hostspec = other->host_spec;
      } else {
         function_return = cl_host_list_append_host(hostlist, hostspec, 0);
         if (function_return != CL_RETVAL_OK) {
            cl_raw_list_unlock(hostlist);
            cl_com_free_hostspec(&hostspec);
            return function_return;
         }
      }

      if (hostspec->resolved_name == nullptr) {
         cl_raw_list_unlock(hostlist);
         return CL_RETVAL_GETHOSTNAME_ERROR;
      }

      if (copy_addr != nullptr && hostspec->hostent != nullptr) {
         memcpy((char *) copy_addr, hostspec->hostent->he->h_addr, sizeof(struct in_addr));
      }
      *unique_hostname = strdup(hostspec->resolved_name);
      if (he_copy != nullptr && hostspec->hostent != nullptr) {
         *he_copy = sge_copy_hostent(hostspec->hostent->he);
      }

      cl_raw_list_unlock(hostlist);
      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   }
#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_DEBUG,"resolved name:", *unique_hostname );
#endif

   ret_val = cl_host_alias_list_get_alias_name(ldata->host_alias_list, *unique_hostname, &alias_name);
   if (ret_val == CL_RETVAL_OK) {
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_DEBUG,"resolved name aliased to", alias_name);
#endif
      sge_free(unique_hostname);
      *unique_hostname = alias_name;
   }

   return CL_RETVAL_OK;
}

/* hostlist must be locked */
int cl_com_read_alias_file(cl_raw_list_t *hostlist) {
   cl_host_list_data_t *ldata = nullptr;
   SGE_STRUCT_STAT sb;
   FILE *fp;
   char alias_file_buffer[LINE_MAX * 4];
   int max_line = LINE_MAX * 4;
   const char *alias_delemiters = "\n\t ,;";
   char printbuf[(2 * CL_MAXHOSTNAMELEN) + 100];

   if (hostlist == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (hostlist->list_data == nullptr) {
      CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
      return CL_RETVAL_PARAMS;
   }

   ldata = (cl_host_list_data_t *) hostlist->list_data;

   ldata->alias_file_changed = 0;

   if (ldata->host_alias_file == nullptr) {
      CL_LOG(CL_LOG_ERROR, "host alias file is not specified");
      return CL_RETVAL_NO_ALIAS_FILE;
   }
   if (SGE_STAT(ldata->host_alias_file, &sb)) {
      CL_LOG(CL_LOG_WARNING, "host alias file is not existing");
      return CL_RETVAL_ALIAS_FILE_NOT_FOUND;
   }
   fp = fopen(ldata->host_alias_file, "r");
   if (!fp) {
      CL_LOG(CL_LOG_ERROR, "can't open host alias file");
      return CL_RETVAL_OPEN_ALIAS_FILE_FAILED;
   }

   CL_LOG_INT(CL_LOG_INFO, "max. supported line length:", max_line);
   while (fgets(alias_file_buffer, sizeof(alias_file_buffer), fp)) {
      char *help = nullptr;
      char *lasts = nullptr;
      char *main_name = nullptr;


      help = strrchr(alias_file_buffer, '\r');
      if (help != nullptr) {
         help[0] = '\0';
      }
      help = strrchr(alias_file_buffer, '\n');
      if (help != nullptr) {
         help[0] = '\0';
      }

      if (alias_file_buffer[0] == '#') {
         CL_LOG_STR(CL_LOG_INFO, "ignoring comment:", alias_file_buffer);
         continue;
      }

      CL_LOG_STR(CL_LOG_INFO, "line:", alias_file_buffer);
      help = strtok_r(alias_file_buffer, alias_delemiters, &lasts);
      if (help != nullptr) {
         cl_com_hostent_t *he = nullptr;
         if (cl_com_gethostbyname(help, &he, nullptr) == CL_RETVAL_OK) {
            main_name = strdup(help); /* he->he->h_name */
            cl_com_free_hostent(&he);
            if (main_name == nullptr) {
               CL_LOG(CL_LOG_ERROR, "malloc() error");
               /* Don't check close state, we already have a malloc() error */
               fclose(fp);
               return CL_RETVAL_MALLOC;
            }
         } else {
            CL_LOG_STR(CL_LOG_ERROR, "mainname in alias file is not resolvable:", help);
            continue;
         }
         while (cl_com_remove_host_alias(main_name) == CL_RETVAL_OK);

         while ((help = strtok_r(nullptr, alias_delemiters, &lasts)) != nullptr) {
            int retval = cl_com_append_host_alias(help, main_name);
            if (retval == CL_RETVAL_OK) {
               snprintf(printbuf, sizeof(printbuf), "\"%s\" aliased to \"%s\"", help, main_name);
               CL_LOG(CL_LOG_INFO, printbuf);
            }
         }
         sge_free(&main_name);
      }
   }
   if (fclose(fp) != 0) {
      return CL_RETVAL_CLOSE_ALIAS_FILE_FAILED;
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Put the re-resolved entries of a copy of the host cache back into the cache
 *
 * Each entry of the copy replaces the entry of the cache it was copied from: the entry with the same unresolved
 * name, or for an address entry one with the same address. Entries the cache got while the copy was resolved are
 * kept, and so is an original resolved later than its copy. An entry of the copy whose original left the cache in
 * the meantime, or which is older than its original, is not put back; it stays in the copy and is freed with it
 * (CS-3347). The caller holds the lock of the cache.
 *
 * @param list_p the cache
 * @param ldata the private data of the cache
 * @param copy the resolved copy; the entries moved into the cache are taken out of it
 * @return nothing
 */
static void
ocs_host_list_merge_refreshed(cl_raw_list_t *list_p, cl_host_list_data_t *ldata, cl_raw_list_t *copy) {
   std::unordered_map<std::string_view, cl_host_list_elem_t *> by_name;
   std::unordered_multimap<in_addr_t, cl_host_list_elem_t *> by_addr;
   for (auto *elem = cl_host_list_get_first_elem(list_p); elem != nullptr; elem = cl_host_list_get_next_elem(elem)) {
      const cl_com_host_spec_t *spec = elem->host_spec;
      if (spec->unresolved_name != nullptr) {
         by_name.emplace(spec->unresolved_name, elem);
      } else if (spec->in_addr != nullptr) {
         by_addr.emplace(spec->in_addr->s_addr, elem);
      }
   }

   cl_host_list_elem_t *next = nullptr;
   for (auto *elem = cl_host_list_get_first_elem(copy); elem != nullptr; elem = next) {
      next = cl_host_list_get_next_elem(elem);
      cl_com_host_spec_t *spec = elem->host_spec;

      cl_host_list_elem_t *original = nullptr;
      if (spec->unresolved_name != nullptr) {
         if (const auto it = by_name.find(spec->unresolved_name); it != by_name.end()) {
            original = it->second;
            by_name.erase(it);
         }
      } else if (spec->in_addr != nullptr) {
         if (const auto it = by_addr.find(spec->in_addr->s_addr); it != by_addr.end()) {
            original = it->second;
            by_addr.erase(it);
         }
      }
      if (original == nullptr || original->host_spec->last_resolve_time > spec->last_resolve_time) {
         continue;
      }

      cl_com_host_spec_t *original_spec = original->host_spec;
      if (original_spec->unresolved_name != nullptr && ldata->ht != nullptr) {
         sge_htable_delete(ldata->ht, original_spec->unresolved_name);
      }
      cl_raw_list_remove_elem(list_p, original->raw_elem);
      cl_com_free_hostspec(&original_spec);
      sge_free(&original);

      cl_raw_list_dechain_elem(copy, elem->raw_elem);
      cl_raw_list_append_dechained_elem(list_p, elem->raw_elem);
      if (spec->unresolved_name != nullptr && ldata->ht != nullptr) {
         sge_htable_store(ldata->ht, spec->unresolved_name, elem);
      }
   }
}

/**
 * @brief Re-resolve the cached hosts whose entries have expired
 *
 * The list is locked while the expired entries are found, unlocked while a copy of the list is resolved, and
 * locked again while the resolved entries are put back. Putting them back replaces only the entries that were
 * copied; an entry another thread added while the copy was resolved stays in the cache (CS-3347). When the list
 * cannot be locked, the lock error is returned; when it cannot be locked again, the resolved copy is dropped and
 * the cache keeps its entries.
 *
 * @param list_p the cache
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_host_list_refresh(cl_raw_list_t *list_p) {
   struct timeval now;
   cl_host_list_elem_t *elem = nullptr;
   cl_host_list_elem_t *act_elem = nullptr;
   cl_host_list_data_t *ldata = nullptr;
   int resolve_host = 0;
   int ret_val = CL_RETVAL_OK;

   cl_com_host_spec_t *elem_host = nullptr;

   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   gettimeofday(&now, nullptr);

   if (const int lock_result = cl_raw_list_lock(list_p); lock_result != CL_RETVAL_OK) {
      return lock_result;
   }
   if (list_p->list_data == nullptr) {
      cl_raw_list_unlock(list_p);
      CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
      return CL_RETVAL_PARAMS;
   }
   ldata = (cl_host_list_data_t *) list_p->list_data;

   if (ldata->alias_file_changed != 0) {
      CL_LOG(CL_LOG_INFO, "host alias file dirty flag is set");
      cl_com_read_alias_file(list_p);
      if (list_p->list_data == nullptr) {
         cl_raw_list_unlock(list_p);
         CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
         return CL_RETVAL_PARAMS;
      }
      ldata = (cl_host_list_data_t *) list_p->list_data;
   }

   if (now.tv_sec == ldata->last_refresh_time) {
      cl_raw_list_unlock(list_p);
      return CL_RETVAL_OK;
   }
   ldata->last_refresh_time = now.tv_sec;

   CL_LOG(CL_LOG_INFO, "checking host entries");
   CL_LOG_INT(CL_LOG_INFO, "number of cached host entries:", (int) cl_raw_list_get_elem_count(list_p));

   elem = cl_host_list_get_first_elem(list_p);
   while (elem != nullptr) {
      act_elem = elem;
      elem = cl_host_list_get_next_elem(elem);
      elem_host = act_elem->host_spec;

      if ((time_t)(elem_host->creation_time + ldata->entry_life_time) < now.tv_sec) {
         /* max entry life time reached, remove entry */
         if (elem_host->unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_WARNING, "entry life timeout for elem:", elem_host->unresolved_name);
            if (ldata->ht != nullptr) {
               sge_htable_delete(ldata->ht, elem_host->unresolved_name);
            }
         } else {
            CL_LOG(CL_LOG_WARNING, "entry life timeout for addr");
         }
         cl_raw_list_remove_elem(list_p, act_elem->raw_elem);

         /* remove element from hash table */
         cl_com_free_hostspec(&elem_host);
         sge_free(&act_elem);
         continue; /* removed entry, continue with next */
      }

      if (resolve_host != 0) {
         /* we already know that we have to resolve at least one host */
         continue;
      }

      if ((time_t)(elem_host->last_resolve_time + ldata->entry_update_time) < now.tv_sec) {
         /* max update timeout is reached, resolving entry */
         if (elem_host->unresolved_name != nullptr) {
            CL_LOG_STR(CL_LOG_WARNING, "update timeout for elem:", elem_host->unresolved_name);
         } else {
            CL_LOG(CL_LOG_WARNING, "update timeout for addr");
         }
         resolve_host = 1;
      }

      if (elem_host->resolve_error != CL_RETVAL_OK) {
         /* this is only for hosts with error state */
         if ((time_t)(elem_host->last_resolve_time + ldata->entry_reresolve_time) < now.tv_sec) {
            if (elem_host->unresolved_name != nullptr) {
               CL_LOG_STR(CL_LOG_WARNING, "reresolve timeout for elem:", elem_host->unresolved_name);
            } else {
               CL_LOG(CL_LOG_WARNING, "reresolve timeout for addr");
            }
            resolve_host = 1;
         }
      }
   }
   cl_raw_list_unlock(list_p);

   if (resolve_host != 0) {
      cl_raw_list_t *host_list_copy = nullptr;
      /* we have to resolve at least one host in this list. Make a copy of this list
         and resolve it, because we don't want to lock the list when hosts are resolved */
      CL_LOG(CL_LOG_WARNING, "do a list copy");
      ret_val = cl_host_list_copy(&host_list_copy, list_p, false);
      if (ret_val == CL_RETVAL_OK) {
         cl_host_list_elem_t *act_elem = nullptr;

         elem = cl_host_list_get_first_elem(host_list_copy);
         while (elem != nullptr) {
            act_elem = elem;
            elem = cl_host_list_get_next_elem(elem);
            elem_host = act_elem->host_spec;
            if ((time_t)(elem_host->last_resolve_time + ldata->entry_update_time) < now.tv_sec ||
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
                     cl_raw_list_remove_elem(host_list_copy, act_elem->raw_elem);
                     cl_com_free_hostspec(&elem_host);
                     sge_free(&act_elem);
                     CL_LOG(CL_LOG_ERROR, "malloc() error");
                     continue;
                  }
                  CL_LOG_STR(CL_LOG_WARNING, "host resolved as:", elem_host->resolved_name);
               }
            }
         }

         /* now we have a up-to-date copy of the original host list */
         if (const int lock_result = cl_raw_list_lock(list_p); lock_result != CL_RETVAL_OK) {
            cl_host_list_cleanup(&host_list_copy);
            return lock_result;
         }
         if (list_p->list_data == nullptr) {
            cl_raw_list_unlock(list_p);
            cl_host_list_cleanup(&host_list_copy);
            CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
            return CL_RETVAL_PARAMS;
         }
         ocs_host_list_merge_refreshed(list_p, (cl_host_list_data_t *) list_p->list_data, host_list_copy);
         cl_raw_list_unlock(list_p);

         CL_LOG(CL_LOG_WARNING, "free list copy");
         ret_val = cl_host_list_cleanup(&host_list_copy);
      }
   }

   return ret_val;
}

/** @brief Drop endpoint entries whose cached resolution has expired
 *
 * The list is locked while the expired entries are removed. When the list cannot be locked, nothing is removed
 * and the lock error is returned (CS-3347).
 *
 * @param list_p the list
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_endpoint_list_refresh(cl_raw_list_t *list_p) {
   struct timeval now;
   cl_endpoint_list_elem_t *act_elem = nullptr;
   cl_endpoint_list_elem_t *elem = nullptr;
   cl_endpoint_list_data_t *ldata = nullptr;

   if (list_p == nullptr || list_p->list_data == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ldata = (cl_endpoint_list_data_t *) list_p->list_data;

   gettimeofday(&now, nullptr);
   if (now.tv_sec < ldata->refresh_interval + ldata->last_refresh_time) {
      return CL_RETVAL_OK;
   }

   ldata->last_refresh_time = now.tv_sec;

   CL_LOG_INT(CL_LOG_INFO, "number of endpoint entries:", (int) cl_raw_list_get_elem_count(list_p));

   // when the list cannot be locked, nothing is removed (CS-3347)
   if (const int lock_result = cl_raw_list_lock(list_p); lock_result != CL_RETVAL_OK) {
      return lock_result;
   }

   elem = cl_endpoint_list_get_first_elem(list_p);
   while (elem != nullptr) {
      act_elem = elem;
      elem = cl_endpoint_list_get_next_elem(elem);

      /* static elements aren't removed */
      if (act_elem->is_static == 0) {
         if (act_elem->last_used + ldata->entry_life_time < now.tv_sec) {
            CL_LOG_STR(CL_LOG_INFO, "removing non static element (life timeout) with comp host:",
                       act_elem->endpoint->comp_host);
            cl_raw_list_remove_elem(list_p, act_elem->raw_elem);
            if (ldata->ht != nullptr && act_elem->endpoint != nullptr && act_elem->endpoint->hash_id != nullptr) {
               sge_htable_delete(ldata->ht, act_elem->endpoint->hash_id);
            }
            cl_com_free_endpoint(&(act_elem->endpoint));
            sge_free(&act_elem);
            continue;
         }
      } else {
         CL_LOG_STR(CL_LOG_INFO, "ignoring static element with comp host:", act_elem->endpoint->comp_host);
      }
   }
   cl_raw_list_unlock(list_p);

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

/** @brief Resolve an address back to a name, through the cache
 *
 * The host list is locked while the cache is searched and again while a newly resolved entry is appended; the
 * name service is called without the lock. When the host list cannot be locked, the lock error is returned and
 * the cache is unchanged (CS-3347). On an error nothing is returned in @p he_copy, also when the name the address
 * resolved to does not resolve back to it.
 *
 * @param addr the address
 * @param unique_hostname receives the canonical name; the caller frees it
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_cached_gethostbyaddr_resolve(struct in_addr *addr, char **unique_hostname,
                                              struct hostent **he_copy, int *system_error_val) {
   cl_host_list_elem_t *elem = nullptr;
   cl_com_host_spec_t *elem_host = nullptr;
   cl_host_list_data_t *ldata = nullptr;
   cl_raw_list_t *hostlist = nullptr;
   int ret_val = CL_RETVAL_OK;
   char *alias_name = nullptr;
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

   if (hostlist->list_data == nullptr) {
      CL_LOG(CL_LOG_ERROR, "hostlist not initalized");
      return CL_RETVAL_PARAMS;
   }
   ldata = (cl_host_list_data_t *) hostlist->list_data;


   if (cl_commlib_get_thread_state() == CL_NO_THREAD || ldata->alias_file_changed != 0) {
      cl_com_host_list_refresh(hostlist);
   }

   if (const int lock_result = cl_raw_list_lock(hostlist); lock_result != CL_RETVAL_OK) {
      return lock_result;
   }
   elem = cl_host_list_get_first_elem(hostlist);
   while (elem != nullptr) {
      elem_host = elem->host_spec;

      /* do we have an unresolved name for this host ? */
      if (elem_host->in_addr != nullptr) {
         if (memcmp(elem_host->in_addr, addr, sizeof(struct in_addr)) == 0) {
            break; /* found addr in cache */
         }
      }
      elem_host = nullptr;
      elem = cl_host_list_get_next_elem(elem);
   }

   if (elem_host != nullptr) {
      if (elem_host->resolved_name == nullptr) {
         CL_LOG(CL_LOG_INFO, "found addr in cache - not resolvable");
         cl_raw_list_unlock(hostlist);
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
#if CL_DO_COMMUNICATION_DEBUG
      CL_LOG_STR(CL_LOG_INFO,"found addr in cache, resolved name:",elem_host->resolved_name);
#endif

      *unique_hostname = strdup(elem_host->resolved_name);
      if (he_copy != nullptr && elem_host->hostent != nullptr) {
         *he_copy = sge_copy_hostent(elem_host->hostent->he);
      }
      cl_raw_list_unlock(hostlist);

      if (*unique_hostname == nullptr) {
         sge_free_hostent(he_copy);
         return CL_RETVAL_MALLOC;
      }
   } else {
      /* resolve the host and add the host to cache */
      struct timeval now;

      int retval = CL_RETVAL_OK;
      cl_com_hostent_t *hostent = nullptr;
      cl_com_host_spec_t *hostspec = nullptr;
      char *hostname = nullptr;
      CL_LOG(CL_LOG_INFO, "addr NOT found in cache");
      cl_raw_list_unlock(hostlist);

      hostspec = (cl_com_host_spec_t *) sge_malloc(sizeof(cl_com_host_spec_t));
      if (hostspec == nullptr) {
         return CL_RETVAL_MALLOC;
      }

      hostspec->unresolved_name = nullptr;
      hostspec->in_addr = (struct in_addr *) sge_malloc(sizeof(struct in_addr));
      if (hostspec->in_addr == nullptr) {
         cl_com_free_hostspec(&hostspec);
         return CL_RETVAL_MALLOC;
      }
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
            if ((retval = cl_raw_list_lock(hostlist)) != CL_RETVAL_OK) {
               cl_com_free_hostspec(&hostspec);
               return retval;
            }
            retval = cl_host_list_append_host(hostlist, hostspec, 0);
            if (retval != CL_RETVAL_OK) {
               cl_raw_list_unlock(hostlist);
               cl_com_free_hostspec(&hostspec);
               return retval;
            }
            cl_raw_list_unlock(hostlist);
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         resolve_name_ok = 1;
         ret_val = cl_host_alias_list_get_alias_name(ldata->host_alias_list, hostent->he->h_name, &alias_name);
         if (ret_val == CL_RETVAL_OK) {
            CL_LOG_STR(CL_LOG_INFO, "resolved addr name aliased to", alias_name);
            if (cl_com_compare_hosts(hostname, alias_name) != CL_RETVAL_OK) {
               resolve_name_ok = 0;
            }
            sge_free(&alias_name);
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
            if ((retval = cl_raw_list_lock(hostlist)) != CL_RETVAL_OK) {
               cl_com_free_hostspec(&hostspec);
               return retval;
            }
            retval = cl_host_list_append_host(hostlist, hostspec, 0);
            if (retval != CL_RETVAL_OK) {
               cl_raw_list_unlock(hostlist);
               cl_com_free_hostspec(&hostspec);
               return retval;
            }
            cl_raw_list_unlock(hostlist);
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         /* if names are equal -> perfect ! , return resolved hostname */
         *unique_hostname = hostname;
      } else {
         /* add dummy host entry */
         if ((retval = cl_raw_list_lock(hostlist)) != CL_RETVAL_OK) {
            cl_com_free_hostspec(&hostspec);
            return retval;
         }
         retval = cl_host_list_append_host(hostlist, hostspec, 0);
         if (retval != CL_RETVAL_OK) {
            cl_raw_list_unlock(hostlist);
            cl_com_free_hostspec(&hostspec);
            return retval;
         }
         cl_raw_list_unlock(hostlist);
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
      cl_com_free_hostspec(&hostspec);
   }
#if CL_DO_COMMUNICATION_DEBUG
   CL_LOG_STR(CL_LOG_DEBUG,"resolved name:", *unique_hostname );
#endif
   ret_val = cl_host_alias_list_get_alias_name(ldata->host_alias_list, *unique_hostname, &alias_name);
   if (ret_val == CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_DEBUG, "resolved name aliased to", alias_name);
      sge_free(unique_hostname);
      *unique_hostname = alias_name;
   }
   return CL_RETVAL_OK;
}

/* Resolves an address, and only if that does not work builds a name from the format.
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
/* cl_com_print_host_info - log a hostent struct

   params:

   cl_com_hostent_t* hostent_p -> pointer to filled cl_com_hostent_t

   return:
      - int - CL_RETVAL_XXXX error number
*/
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

/****** cl_communication/cl_com_connection_request_handler_setup() *************
*  NAME
*     cl_com_connection_request_handler_setup() -- Setup service
*
*  SYNOPSIS
*     int cl_com_connection_request_handler_setup(cl_com_connection_t*
*     connection)
*
*  FUNCTION
*     This function is used to setup a connection service handler. All service
*     specific setup is done here. When the setup was done the connection can
*     be used to call cl_com_connection_request_handler(). To shutdown the
*     service a call to cl_com_connection_request_handler_cleanup() must be done.
*
*     This function is only a wrapper for the correct
*     cl_com_xxx_connection_request_handler_setup() function of the selected
*     framework.
*
*  INPUTS
*     cl_com_connection_t* connection - pointer to a inizialized connection
*
*  RESULT
*     int - CL_RETVAL_XXXX error or CL_RETVAL_OK on success
*
*  SEE ALSO
*     cl_communication/cl_com_connection_request_handler_cleanup()
*     cl_communication/cl_com_connection_request_handler()
*******************************************************************************/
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
         case CL_CT_SSL: {
            retval = cl_com_ssl_connection_request_handler_setup(connection, only_prepare_service);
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


/****** cl_communication/cl_com_connection_request_handler() *******************
*  NAME
*     cl_com_connection_request_handler() -- Get new incomming connections
*
*  SYNOPSIS
*     int cl_com_connection_request_handler(cl_com_connection_t* connection,
*     cl_com_connection_t** new_connection, int timeout_val_sec, int
*     timeout_val_usec)
*
*  FUNCTION
*     This wrapper function will call the correct
*     cl_com_xxx_connection_request_handler() function for the selected
*     framework.
*
*     It will create a new connection pointer and sets new_connection to the
*     new connection when connection requests are queueing. new_connection
*     must point to nullptr when calling this function.
*
*     The new connection must be handled (and erased) by the caller of this
*     function.
*
*  INPUTS
*     cl_com_connection_t* connection      - pointer to service connection
*                                            struct. (Created with a call to
*                                            cl_com_connection_request_handler_setup())
*     cl_com_connection_t** new_connection - pointer to an address of a cl_com_connection_t
*                                            struct. (will be set to a new
*                                            connection)
*     int timeout_val_sec                  - timeout in sec
*     int timeout_val_usec                 - timeout in usec
*
*  RESULT
*     int - CL_RETVAL_XXXX error or CL_RETVAL_OK on success
*
*  SEE ALSO
*     cl_communication/cl_com_connection_request_handler_cleanup()
*     cl_communication/cl_com_connection_request_handler_setup()
*     cl_communication/cl_com_connection_request_handler()
*******************************************************************************/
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
         case CL_CT_SSL: {
            retval = cl_com_ssl_connection_request_handler(connection, new_connection);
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
            case CL_CT_SSL: {
               (*new_connection)->connection_state = CL_ACCEPTING;
               (*new_connection)->connection_sub_state = CL_COM_ACCEPT_INIT;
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

/****** cl_communication/cl_com_connection_request_handler_cleanup() ***********
*  NAME
*     cl_com_connection_request_handler_cleanup() -- cleanup service
*
*  SYNOPSIS
*     int cl_com_connection_request_handler_cleanup(cl_com_connection_t*
*     connection)
*
*  FUNCTION
*     This wrapper function calls the correct
*     cl_com_xxx_connection_request_handler_cleanup() function to shutdown a
*     server connection.
*
*  INPUTS
*     cl_com_connection_t* connection - open service connection struct
*
*  RESULT
*     int - CL_RETVAL_XXXX error or CL_RETVAL_OK on success
*
*  SEE ALSO
*     cl_communication/cl_com_connection_request_handler()
*     cl_communication/cl_com_connection_request_handler_setup()
*******************************************************************************/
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
         case CL_CT_SSL: {
            return cl_com_ssl_connection_request_handler_cleanup(connection);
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



/****** cl_communication/cl_com_open_connection_request_handler() **************
*  NAME
*     cl_com_open_connection_request_handler() -- Check for incomming data
*
*  SYNOPSIS
*     int cl_com_open_connection_request_handler(int framework_type,
*     cl_raw_list_t* connection_list, int timeout)
*
*  FUNCTION
*     This function is a wrapper for the correct
*     cl_com_xxx_open_connection_request_handler() function of the selected
*     framework.
*
*     This function will set the connection data_read_flag if there is any
*     data to read from this connection.
*
*  INPUTS
*     int framework_type             - framework type of connection list
*     cl_raw_list_t* connection_list - list of connections to check
*     int timeout                    - timeout
*
*  RESULT
*     int - CL_RETVAL_XXXX error or CL_RETVAL_OK on success
*
*  SEE ALSO
*     cl_tcp_framework/cl_com_tcp_open_connection_request_handler()
*******************************************************************************/
/* WARNING connection list must be locked */
int cl_com_open_connection_request_handler(cl_com_poll_t *poll_handle, cl_com_handle_t *handle, int timeout_val_sec,
                                           int timeout_val_usec, cl_select_method_t select_mode)
{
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
            return cl_com_tcp_open_connection_request_handler(poll_handle, handle, handle->connection_list,
                                                              service_connection,
                                                              sec_param, usec_rest, select_mode);
         }
         case CL_CT_SSL: {
            return cl_com_ssl_open_connection_request_handler(poll_handle, handle, handle->connection_list,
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
 * client's endpoint, enters a unique endpoint into the hash table of the connection list and sends the CRM.
 * With a timeout of 0 the function returns after one read try, and the caller calls it again. The caller holds
 * the lock of the connection list.
 *
 * On the client side it sends the CM and reads the CRM. Only a CRM that admits the connection and names the local
 * host hands over the component id and the parameters (CS-3462); a refusing CRM, one without `<rdata>` (CS-3461)
 * or a host mismatch leaves the connection #CL_CLOSING and still returns #CL_RETVAL_OK.
 *
 * @param connection_list the handle's connections
 * @param elem the connection being completed
 * @param timeout when to give up
 * @param select_mode what the connection was polled for
 * @return #CL_RETVAL_OK when the connection is connected, or on the client side when a CRM refused it (see above),
 *         #CL_RETVAL_UNCOMPLETE_READ while waiting for client data, #CL_RETVAL_UNCOMPLETE_WRITE when not all data
 *         could be sent, else a `CL_RETVAL_*` code
 */
int cl_com_connection_complete_request(cl_raw_list_t *connection_list, cl_connection_list_elem_t *elem, long timeout,
                                       cl_select_method_t select_mode) {
   struct timeval now;
   int retval = CL_RETVAL_OK;
   cl_com_CM_t *cm_message = nullptr;
   cl_com_CRM_t *crm_message = nullptr;
   char *unique_host = nullptr;
   struct in_addr tmp_addr;
   int do_read_select = 0;
   int do_write_select = 0;
   char tmp_buffer[MAX_STRING_SIZE];
   cl_com_connection_t *connection = nullptr;
   cl_connection_list_data_t *ldata = nullptr;

   unsigned long data_read = 0;
   unsigned long data_to_read;
   unsigned long data_written = 0;
   int connect_port = -1;


   if (elem == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection elem");
      return CL_RETVAL_PARAMS;
   } else {
      connection = elem->connection;
   }
   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection");
      return CL_RETVAL_PARAMS;
   }
   if (connection->connection_state != CL_CONNECTING) {
      CL_LOG(CL_LOG_ERROR, "connection state is not connecting");
      return CL_RETVAL_ALLREADY_CONNECTED;
   }
   if (connection_list == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection list");
      return CL_RETVAL_PARAMS;
   }
   if (connection_list->list_data == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection data struct");
      return CL_RETVAL_PARAMS;
   } else {
      ldata = (cl_connection_list_data_t *)connection_list->list_data;
   }
   if (ldata->r_ht == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no hash table availabe");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   // A previous SSL_write might have reported SSL_ERROR_WANT_WRITE or SSL_ERROR_WANT_READ.
   // In this case we have to repeate the SSL_write call, even if the socket is ready to read.
#if defined(OCS_WITH_OPENSSL)
   if (cl_com_tcp_write_repeat_required(elem->connection)) {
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
         cl_byte_t *tmp_connect_message_buffer = nullptr;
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
                  tmp_connect_message_buffer = (cl_byte_t *) sge_malloc(
                          connection->read_gmsh_header->dl * sizeof(cl_byte_t));
                  memcpy(tmp_connect_message_buffer,
                         &(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                         connection->read_gmsh_header->dl);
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
            if (tmp_connect_message_buffer != nullptr) {
               sge_free(&tmp_connect_message_buffer);
            }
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
            if (tmp_connect_message_buffer != nullptr) {
               sge_free(&tmp_connect_message_buffer);
            }
            return CL_RETVAL_MALLOC;
         }

         if (connection->client_dst == nullptr) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            if (tmp_connect_message_buffer != nullptr) {
               sge_free(&tmp_connect_message_buffer);
            }
            return CL_RETVAL_MALLOC;
         }

         if ((retval = cl_com_connection_get_connect_port(connection, &connect_port)) != CL_RETVAL_OK) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            if (tmp_connect_message_buffer != nullptr) {
               sge_free(&tmp_connect_message_buffer);
            }
            return retval;
         }
         if (connect_port != 0) {
            CL_LOG(CL_LOG_ERROR, "unexpected error: connect port should be still 0 here");
         } else if ((retval = cl_com_connection_set_connect_port(connection, (int) cm_message->port)) != CL_RETVAL_OK) {
            cl_com_free_endpoint(&(connection->remote));
            cl_com_free_cm_message(&cm_message);
            if (tmp_connect_message_buffer != nullptr) {
               sge_free(&tmp_connect_message_buffer);
            }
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
                     dummy_message->message = tmp_connect_message_buffer;
                     tmp_connect_message_buffer = nullptr;
                     dummy_message->message_length = connection->read_gmsh_header->dl;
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
         if (tmp_connect_message_buffer != nullptr) {
            sge_free(&tmp_connect_message_buffer);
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
               /* This is not working for disabled hash */
               while (cl_connection_list_get_elem_endpoint(connection_list, connection->remote) != nullptr) {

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
                        static_cast<u_long32>(connection->local->comp_id),
                        connection->client_dst->comp_host,
                        connection->client_dst->comp_name,
                        static_cast<u_long32>(connection->client_dst->comp_id));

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
               cl_connection_list_elem_t *tmp_elem = nullptr;
               /************************************
               * check duplicate endpoint entries  *
               ************************************/
               /* connection list is locked by calling function , so we do not need to lock the connection list */
               /* This is not working for disabled hash */

               if ((tmp_elem = cl_connection_list_get_elem_endpoint(connection_list, connection->remote)) != nullptr) {
                  /* endpoint is not unique, check already connected endpoint */
                  cl_com_connection_t *tmp_con = tmp_elem->connection;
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
                           static_cast<u_long32>(connection->remote->comp_id));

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
                  CL_LOG(CL_LOG_INFO, "new client is unique, add it to hash");

                  /*
                   * insert into hash
                   *
                   * Incoming (accepted) connections are added to the hash when the
                   * client endpoint name is resovled. Here the client is unique and
                   * we can create a hash key for the endpoint. The lookup above ran under
                   * the same list lock, so the store cannot meet another connection's entry;
                   * if it did, it logs, leaves that entry and refuses this client (CS-3347).
                   */
                  if (!ocs_connection_list_hash_store(connection_list, elem)) {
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
                              static_cast<u_long32>(connection->remote->comp_id));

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
                              static_cast<u_long32>(connection->remote->comp_id),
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
                              static_cast<u_long32>(connection->remote->comp_id));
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
                           cl_string_list_elem_t* elem = nullptr;
                           int is_ok = 0;
                           if ( check_allowed_host_list != 0) {
                              cl_raw_list_lock(connection->handler->allowed_host_list);
                              for (elem = cl_string_list_get_first_elem(connection->handler->allowed_host_list) ;
                                   elem != nullptr;
                                   elem = cl_string_list_get_next_elem(elem)) {
                                 char* resolved_host = nullptr;
                                 retval = cl_com_cached_gethostbyname(elem->string, &resolved_host, nullptr, nullptr, nullptr );
                                 if (retval == CL_RETVAL_OK && resolved_host != nullptr) {
                                    if(cl_com_compare_hosts(resolved_host, connection->client_host_name) == CL_RETVAL_OK) {
                                       is_ok = 1;
                                       sge_free(&resolved_host);
                                       break;
                                    }
                                 }
                                 sge_free(&resolved_host);
                              }
                              cl_raw_list_unlock(connection->handler->allowed_host_list);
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
                           dummy_message->message = (cl_byte_t *) &connection->data_write_buffer[crm_pos];
                           dummy_message->message_length = connection->data_write_buffer_pos - crm_pos;
                           break;
                        }
                     }
                     cl_com_add_debug_message(connection, nullptr, dummy_message);
                     dummy_message->message = nullptr;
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

         if (cl_raw_list_get_elem_count(connection->send_message_list) == 0) {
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

         if (cl_raw_list_get_elem_count(connection->send_message_list) == 0) {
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

         /* A CRM without <rdata> names no service: there is nothing to compare the host with and no component id to
          * take over, so the connection is refused (CS-3461). A denial was reported above already. */
         if (crm_message->rdata == nullptr) {
            CL_LOG(CL_LOG_ERROR, "connect response message carries no rdata, closing the connection");
            if (connection->connection_state == CL_CONNECTED) {
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR,
                                                 "connect response message without rdata");
            }
            connection->connection_state = CL_CLOSING;
            connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
            connection->statistic->real_bytes_received =
                    connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
            cl_com_free_crm_message(&crm_message);
            return CL_RETVAL_OK;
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

         /* Only a CRM that admits the connection hands over a component id and parameters; a refused connection, by
          * the service or by the host check above, leaves both as they were (CS-3462). */
         if (connection->connection_state != CL_CONNECTED) {
            cl_com_free_crm_message(&crm_message);
            return CL_RETVAL_OK;
         }

         if (connection->local->comp_id == 0) {
            connection->local->comp_id = crm_message->rdata->comp_id;
            CL_LOG_INT(CL_LOG_INFO, "requested local component id from server is", (int) connection->local->comp_id);
         }

         // here we fetch the parameter from crm_message,
         // parse it into tokens and
         // set the parameter list values
         if (crm_message->params != nullptr && *crm_message->params != '\0') {
            char *token = nullptr;
            struct saved_vars_s *context = nullptr;

            token = sge_strtok_r(crm_message->params, ":", &context);

            while (token != nullptr) {
               char *sub_token1 = nullptr;
               char *sub_token2 = nullptr;
               struct saved_vars_s *context2 = nullptr;

               sub_token1 = sge_strtok_r(token, "=", &context2);
               sub_token2 = sge_strtok_r(nullptr, "=", &context2);
               CL_LOG_STR(CL_LOG_INFO, "setting parameter, got from CRM:", sub_token1);
               CL_LOG_STR(CL_LOG_INFO, "setting value, got from CRM:", sub_token2);
               cl_com_set_parameter_list_value(sub_token1, sub_token2);
               sge_free_saved_vars(context2);

               token = sge_strtok_r(nullptr, ":", &context);
            }
            sge_free_saved_vars(context);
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
               int timeout = atoi(gdi_timeout);
               cl_com_set_synchron_receive_timeout(connection->handler, timeout);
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
      case CL_CT_SSL: {
         return cl_com_ssl_connection_complete_accept(connection, timeout);

      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

int cl_com_read(cl_com_connection_t *connection, cl_byte_t *message, unsigned long size, unsigned long *only_one_read) {

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   switch (connection->framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return cl_com_tcp_read(connection, message, size, only_one_read);
      }
      case CL_CT_SSL: {
         return cl_com_ssl_read(connection, message, size, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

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
      case CL_CT_SSL: {
         return cl_com_ssl_connection_complete_shutdown(connection);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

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
      case CL_CT_SSL: {
         return cl_com_ssl_write(connection, message, size, only_one_write);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

