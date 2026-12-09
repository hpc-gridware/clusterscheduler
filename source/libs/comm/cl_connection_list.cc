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

/** @file
 * @brief A handle's connections: the close sweep and the endpoint key
 *
 * The connections themselves are an ocs::comm::ConnectionList, see `ocs_ConnectionList.h` (CS-3262).
 */

#include <cstdio>
#include <cstring>
#include <vector>
#include <sys/time.h>

#include "uti/ocs_ScopedLock.h"

#include "comm/cl_connection_list.h"
#include "comm/ocs_AppMessageQueue.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_MessageList.h"
#include "comm/cl_communication.h"

/** @brief Render an endpoint as `addr:name:id`, the key of the endpoint in the commlib hash tables
 *
 * The parts are separated, so that different endpoints get different keys (CS-3347): the address and the id
 * are numbers without a `:`, so the first and the last `:` delimit the name, whatever it contains. Without a
 * separator "execd1" with id 2 and "execd" with id 12 on one host got the same key.
 *
 * @param endpoint the endpoint
 * @return the text, which the caller frees, or nullptr
 */
char *cl_create_endpoint_string(cl_com_endpoint_t *endpoint) {
   char help[2048]; /* max length of endpoint name is 256 */
   if (endpoint == nullptr) {
      return nullptr;
   }
   snprintf(help, sizeof(help), "%lu:%s:%lu", (unsigned long) endpoint->addr.s_addr, endpoint->comp_name,
            endpoint->comp_id);
   return strdup(help);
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
