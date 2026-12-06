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
 * @brief A handle's connections
 */

#include <cstdio>
#include <cerrno>
#include <cstring>
#include <sys/time.h>
#include <arpa/inet.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_stdlib.h"

#include "comm/cl_connection_list.h"
#include "comm/cl_app_message_queue.h"
#include "comm/cl_message_list.h"
#include "comm/cl_communication.h"
#include "comm/lists/cl_raw_list_lock.h"

/** @brief Create a connection list
 * @param list_p receives the new list
 * @param list_name name for log messages
 * @param enable_locking create the mutex
 * @param create_hash build the lookup table
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_connection_list_setup(cl_raw_list_t **list_p, const char *list_name, int enable_locking, bool create_hash) {
   cl_connection_list_data_t *ldata = nullptr;
   int ret_val;
   ldata = (cl_connection_list_data_t *) sge_malloc(sizeof(cl_connection_list_data_t));
   if (ldata == nullptr) {
      return CL_RETVAL_MALLOC;
   }
   ldata->last_nr_of_descriptors = 0;
   ldata->select_not_called_count = 0;

   ret_val = cl_raw_list_setup(list_p, list_name, enable_locking);
   if (ret_val != CL_RETVAL_OK) {
      sge_free(&ldata);
      return ret_val;
   }

   /* create hashtable */
   if (create_hash) {
      ldata->r_ht = sge_htable_create(4, dup_func_string, ocs_htable_release_string,
                                      hash_func_string, hash_compare_string);
      if (ldata->r_ht == nullptr) {
         cl_raw_list_cleanup(list_p);
         sge_free(&ldata);
         return CL_RETVAL_MALLOC;
      }
      CL_LOG_INT(CL_LOG_INFO, "created hash table with size =", 4);
   } else {
      ldata->r_ht = nullptr;
      CL_LOG(CL_LOG_INFO, "created NO hash table!");
   }

   /* set private list data */
   (*list_p)->list_data = ldata;
   return ret_val;
}

/** @brief Free the connection list and everything in it
 * @param list_p the list, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_connection_list_cleanup(cl_raw_list_t **list_p) {
   cl_connection_list_data_t *ldata = nullptr;


   if (list_p == nullptr || *list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* clean list private data */
   ldata = (cl_connection_list_data_t *)(*list_p)->list_data;
   (*list_p)->list_data = nullptr;
   if (ldata != nullptr) {
      if (ldata->r_ht != nullptr) {
         sge_htable_destroy(ldata->r_ht);
      }
      sge_free(&ldata);
   }

   return cl_raw_list_cleanup(list_p);
}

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

/** @brief Enter a list element into the hash table of its connection list under the key of its remote endpoint
 *
 * sge_htable_store() replaces an entry with the same key silently; the connection of that entry could then
 * neither be found nor taken out of the hash table any more. So the function refuses a key the hash table
 * holds for another element and logs that (CS-3347). The caller holds the list lock.
 *
 * @param list_p the connection list
 * @param elem the element, in the list already
 * @return true if the element is in the hash table now, or nothing is to be stored because the list has no hash
 *         table or the connection no remote endpoint key; false if the hash table holds the key for another
 *         element
 */
bool ocs_connection_list_hash_store(cl_raw_list_t *list_p, const cl_connection_list_elem_t *elem) {
   const auto *ldata = static_cast<cl_connection_list_data_t *>(list_p->list_data);
   const cl_com_endpoint_t *remote = elem->connection->remote;
   if (ldata == nullptr || ldata->r_ht == nullptr || remote == nullptr || remote->hash_id == nullptr) {
      return true;
   }
   const void *found = nullptr;
   if (sge_htable_lookup(ldata->r_ht, remote->hash_id, &found) == True && found != elem) {
      CL_LOG_STR(CL_LOG_ERROR, "connection list hash table holds the endpoint for another connection:",
                 remote->hash_id);
      return false;
   }
   sge_htable_store(ldata->r_ht, remote->hash_id, elem);
   return true;
}

/** @brief Take a list element out of the hash table of its connection list
 *
 * Deletes the entry under the key of the element's remote endpoint only if the entry is this element: a
 * connection that never got into the hash table, e.g. an accepted connection refused before its endpoint was
 * known to be unique, has the key of another connection's entry (CS-3347). The caller holds the list lock.
 *
 * @param list_p the connection list
 * @param elem the element
 * @return nothing
 */
void ocs_connection_list_hash_delete(cl_raw_list_t *list_p, const cl_connection_list_elem_t *elem) {
   const auto *ldata = static_cast<cl_connection_list_data_t *>(list_p->list_data);
   const cl_com_endpoint_t *remote = elem->connection->remote;
   if (ldata == nullptr || ldata->r_ht == nullptr || remote == nullptr || remote->hash_id == nullptr) {
      return;
   }
   const void *found = nullptr;
   if (sge_htable_lookup(ldata->r_ht, remote->hash_id, &found) == True && found == elem) {
      sge_htable_delete(ldata->r_ht, remote->hash_id);
   }
}

/** @brief Add a connection to a handle
 *
 * The function either adds the connection completely or leaves no trace (CS-3347):
 * - #CL_RETVAL_OK: the connection is in the list and, if its remote endpoint has a hash id and the list a hash
 *   table, in the hash table. The list references it from now on, the caller must not free it. This holds
 *   also when unlocking the list fails after the connection was added: that failure is logged, not returned,
 *   because the caller would otherwise free a connection the list still references.
 * - any other code: neither the list nor its hash table references the connection, and what the function
 *   allocated is freed again. The connection stays the caller's, who has to close it. The hash table holding
 *   the connection's endpoint for another connection already gives #CL_RETVAL_ENDPOINT_NOT_UNIQUE.
 *
 * @param list_p the list
 * @param connection the connection
 * @param do_lock take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK if the connection was added, else a `CL_RETVAL_*` code
 */
int cl_connection_list_append_connection(cl_raw_list_t *list_p, cl_com_connection_t *connection, int do_lock) {
   cl_connection_list_elem_t *new_elem = nullptr;

   if (connection == nullptr || list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* add new element list */
   new_elem = (cl_connection_list_elem_t *) sge_malloc(sizeof(cl_connection_list_elem_t));
   if (new_elem == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   new_elem->connection = connection;

   /* lock the list */
   cl::RawListLock list_lock(list_p, do_lock != 0);
   if (!list_lock.ok()) {
      sge_free(&new_elem);
      return list_lock.error();
   }

   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);
   if (new_elem->raw_elem == nullptr) {
      list_lock.unlock();
      sge_free(&new_elem);
      return CL_RETVAL_MALLOC;
   }

   /*
    * insert into hash
    *
    * The endpoint is added to the hash if its endpoint data is already filled.
    * This is the case for all connections which are opened by the local handle (application).
    * For remote client connections (which are accepted by local handle) this is not the case.
    * Client connections are added when the endpoint is resolved (CRM message is generated).
    */
   if (!ocs_connection_list_hash_store(list_p, new_elem)) {
      cl_raw_list_remove_elem(list_p, new_elem->raw_elem);
      list_lock.unlock();
      sge_free(&new_elem);
      return CL_RETVAL_ENDPOINT_NOT_UNIQUE;
   }

   // the connection is in the list now: an unlock failure must not make the caller free it
   if (list_lock.unlock() != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "added connection, but could not unlock the connection list");
   }
   return CL_RETVAL_OK;
}

/** @brief Take a connection out of a handle
 *
 * The counterpart of cl_connection_list_append_connection() (CS-3347): the function either removes the
 * connection completely or changes nothing.
 * - #CL_RETVAL_OK: neither the list nor its hash table references the connection any longer, and the list
 *   element is freed. The connection itself is not touched, it belongs to the caller again. This holds also
 *   when unlocking the list fails after the connection was removed: that failure is logged, not returned,
 *   because the caller would otherwise take the connection for still referenced by the list.
 * - any other code: the list is unchanged, a connection that was in it stays there.
 *
 * @param list_p the list
 * @param connection the connection
 * @param do_lock take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK if the connection was removed, #CL_RETVAL_CONNECTION_NOT_FOUND if it was not in the list,
 *         else a `CL_RETVAL_*` code
 */
int cl_connection_list_remove_connection(cl_raw_list_t *list_p, cl_com_connection_t *connection, int do_lock) {
   if (list_p == nullptr || connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   /* lock list */
   cl::RawListLock list_lock(list_p, do_lock != 0);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /*
    * The hash table finds the element fast, but it holds only connections whose endpoint was unique when they
    * were entered: its entry for the endpoint may be another connection's (CS-3347), then search the list.
    */
   cl_connection_list_elem_t *elem = nullptr;
   const auto *ldata = static_cast<cl_connection_list_data_t *>(list_p->list_data);
   if (ldata->r_ht != nullptr && connection->remote != nullptr && connection->remote->hash_id != nullptr) {
      const void *found = nullptr;
      if (sge_htable_lookup(ldata->r_ht, connection->remote->hash_id, &found) == True &&
          static_cast<const cl_connection_list_elem_t *>(found)->connection == connection) {
         elem = static_cast<cl_connection_list_elem_t *>(const_cast<void *>(found));
      }
   }
   if (elem == nullptr) {
      elem = cl_connection_list_get_first_elem(list_p);
      while (elem != nullptr && elem->connection != connection) {
         elem = cl_connection_list_get_next_elem(elem);
      }
   }
   if (elem != nullptr) {
      ocs_connection_list_hash_delete(list_p, elem);
      cl_raw_list_remove_elem(list_p, elem->raw_elem);
   }

   const int unlock_result = list_lock.unlock();
   if (elem == nullptr) {
      // nothing changed, so an unlock failure is the result
      return unlock_result != CL_RETVAL_OK ? unlock_result : CL_RETVAL_CONNECTION_NOT_FOUND;
   }

   // the connection is out of the list now: an unlock failure must not make the caller believe it is still in it
   if (unlock_result != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "removed connection, but could not unlock the connection list");
   }
   sge_free(&elem);
   return CL_RETVAL_OK;
}

/** @brief Release every connection that has finished closing
 *
 * A connection is not freed the moment it closes - it may still be referenced
 * from a message queue - so the service thread sweeps them here instead.
 *
 * A connection is taken out of the list and the hash table while the list is locked and is closed after the
 * list is unlocked. When unlocking fails, the failure is logged and the taken connections are closed anyway,
 * because nothing references them any longer (CS-3347). When the received message queue or a message list of a
 * connection cannot be locked, the connection is logged and leaked instead of freed, because the queue may still
 * reference it.
 *
 * @param handle the handle
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code; when connections were taken out, the result of
 *         closing them, not the unlock error. The callers ignore it.
 */
int cl_connection_list_destroy_connections_to_close(cl_com_handle_t *handle) {
   int ret_val = CL_RETVAL_OK;
   bool timeout_flag = cl_com_get_ignore_timeouts_flag();
   cl_connection_list_elem_t *elem = nullptr;
   cl_connection_list_elem_t *act_elem = nullptr;
   cl_com_connection_t *connection = nullptr;
   cl_raw_list_t *delete_connections = nullptr;
   struct timeval now;

   if (handle == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (handle->connection_list == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock list */
   cl::RawListLock connection_list_lock(handle->connection_list);
   if (!connection_list_lock.ok()) {
      return connection_list_lock.error();
   }

   gettimeofday(&now, nullptr);
   elem = cl_connection_list_get_first_elem(handle->connection_list);
   while (elem != nullptr) {
      act_elem = elem;
      elem = cl_connection_list_get_next_elem(elem);
      connection = act_elem->connection;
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

            if (cl_raw_list_get_elem_count(connection->received_message_list) == 0 &&
                cl_raw_list_get_elem_count(connection->send_message_list) == 0 &&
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
                     continue; /* skip this connection this time */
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
            continue; /* skip this connection this time */
         }

         /* We can remove and delete this connection */
         if (delete_connections == nullptr) {
            if (cl_connection_list_setup(&delete_connections, "delete_connections", 0, false) != CL_RETVAL_OK) {
               continue; /* skip this connection this time */
            }
         }

         handle->statistic->bytes_sent += connection->statistic->bytes_sent;
         handle->statistic->bytes_received += connection->statistic->bytes_received;
         handle->statistic->real_bytes_sent += connection->statistic->real_bytes_sent;
         handle->statistic->real_bytes_received += connection->statistic->real_bytes_received;

         // only the connection's own hash entry: a refused connection may carry another connection's key
         ocs_connection_list_hash_delete(handle->connection_list, act_elem);
         cl_raw_list_dechain_elem(handle->connection_list, act_elem->raw_elem);

         cl_raw_list_append_dechained_elem(delete_connections, act_elem->raw_elem);
      }
   }

   /* unlock list */
   if ((ret_val = connection_list_lock.unlock()) != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "error unlocking list");
   }

   /* ATTENTION: This code is executed without having the connection list lock !!! */
   if (delete_connections != nullptr) {
      cl_com_message_t *message = nullptr;
      cl_message_list_elem_t *message_list_elem = nullptr;

      {
         ocs::uti::ScopedMutex messages_ready_lock("messages_ready_mutex", handle->messages_ready_mutex);
         cl::RawListLock received_queue_lock(handle->received_message_queue);
         if (!received_queue_lock.ok()) {
            // the queue may still reference the connections: leak them rather than free what it points to
            CL_LOG_STR(CL_LOG_ERROR, "cannot lock received message queue, connections are not freed:",
                       cl_get_error_text(received_queue_lock.error()));
            ret_val = received_queue_lock.error();
         }
         while (received_queue_lock.ok() &&
                (elem = cl_connection_list_get_first_elem(delete_connections)) != nullptr) {
            /* get connection from elem */
            connection = elem->connection;

            cl::RawListLock received_list_lock(connection->received_message_list);
            if (!received_list_lock.ok()) {
               // its unread messages may be in the received queue: leak the connection instead of freeing it
               CL_LOG_STR(CL_LOG_ERROR, "cannot lock received message list, connection is not freed:",
                          cl_get_error_text(received_list_lock.error()));
               cl_raw_list_remove_elem(delete_connections, elem->raw_elem);
               sge_free(&elem);
               continue;
            }
            while ((message_list_elem = cl_message_list_get_first_elem(connection->received_message_list)) != nullptr) {
               message = message_list_elem->message;
               if (message->message_state == CL_MS_READY) {
                  /* decrease counter for ready messages */
                  handle->messages_ready_for_read = handle->messages_ready_for_read - 1;
                  cl_app_message_queue_remove(handle->received_message_queue, connection, 0, false);
               }
               CL_LOG(CL_LOG_ERROR, "deleting unread message for connection");
#if 0
               /* only debugging ... */
               if (message->message_length != 0) {
                  CL_LOG_INT(CL_LOG_ERROR,"connection sub_state:",connection->connection_sub_state);
                  CL_LOG(CL_LOG_ERROR,"deleting unread message for connection");
                  CL_LOG_INT(CL_LOG_ERROR,"message state is:", (int)message->message_state);
                  CL_LOG_INT(CL_LOG_ERROR,"message length:", (int)message->message_length);
                  CL_LOG_INT(CL_LOG_ERROR,"message df:", (int)message->message_df);
                  CL_LOG_INT(CL_LOG_ERROR,"message mat:", (int)message->message_mat);
               }
#endif

               cl_raw_list_remove_elem(connection->received_message_list, message_list_elem->raw_elem);
               sge_free(&message_list_elem);
               cl_com_free_message(&message);
            }
            received_list_lock.unlock();

            /* remove all messages from send_message_list */
            cl::RawListLock send_list_lock(connection->send_message_list);
            if (!send_list_lock.ok()) {
               // the messages it may still hold cannot be removed safely: leak the connection instead of freeing it
               CL_LOG_STR(CL_LOG_ERROR, "cannot lock send message list, connection is not freed:",
                          cl_get_error_text(send_list_lock.error()));
               cl_raw_list_remove_elem(delete_connections, elem->raw_elem);
               sge_free(&elem);
               continue;
            }
            while ((message_list_elem = cl_message_list_get_first_elem(connection->send_message_list)) != nullptr) {
               message = message_list_elem->message;
               CL_LOG(CL_LOG_ERROR, "deleting unsend message for connection");
               cl_raw_list_remove_elem(connection->send_message_list, message_list_elem->raw_elem);
               sge_free(&message_list_elem);
               cl_com_free_message(&message);
            }
            send_list_lock.unlock();

            /* remove elem from delete_connections list */
            cl_raw_list_remove_elem(delete_connections, elem->raw_elem);
            sge_free(&elem);

            /* close connection and free stuff */
            if ((ret_val = cl_com_close_connection(&connection)) != CL_RETVAL_OK) {
               CL_LOG(CL_LOG_ERROR, "error closing connection");
            }
         }
         received_queue_lock.unlock();
      }

      cl_connection_list_cleanup(&delete_connections);
   }
   return ret_val;
}

/** @brief The first connection
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_connection_list_elem_t *cl_connection_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_connection_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last connection
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_connection_list_elem_t *cl_connection_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);
   if (raw_elem) {
      return (cl_connection_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_connection_list_elem_t *cl_connection_list_get_next_elem(cl_connection_list_elem_t *elem) {  /* CR check */

   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_connection_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_connection_list_elem_t *cl_connection_list_get_last_elem(cl_connection_list_elem_t *elem) {  /* CR check */

   cl_raw_list_elem_t *last_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_connection_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief Find the connection to a peer
 * @param list_p the list
 * @param endpoint who the peer is
 * @return the element, or nullptr
 */
cl_connection_list_elem_t *cl_connection_list_get_elem_endpoint(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint) {
   cl_connection_list_elem_t *elem = nullptr;

   if (list_p != nullptr && endpoint != nullptr) {
      cl_connection_list_data_t *ldata = nullptr;
      ldata = (cl_connection_list_data_t *)list_p->list_data;
      if (ldata->r_ht != nullptr && endpoint->hash_id != nullptr) {
         if (sge_htable_lookup(ldata->r_ht, endpoint->hash_id, (const void **) &elem) == True) {
            return elem;
         }
      } else {
         /* Search without having hash table */
         CL_LOG(CL_LOG_INFO, "no hash table available, searching sequential");
         elem = cl_connection_list_get_first_elem(list_p);
         while (elem != nullptr) {
            if (elem->connection != nullptr) {
               if (cl_com_compare_endpoints(elem->connection->remote, endpoint) == 1) {
                  /* found matching element */
                  return elem;
               }
            }
            elem = cl_connection_list_get_next_elem(elem);
         }
      }
   }
   return nullptr;
}
