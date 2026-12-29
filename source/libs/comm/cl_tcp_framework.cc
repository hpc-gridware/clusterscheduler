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
 * @brief The poll loop of the TCP transport
 *
 * Waits with `poll()` on the sockets of the connections of a handle, for
 * #CL_CT_TCP and #CL_CT_SSL_TLS alike. Connecting, listening, accepting,
 * reading and writing are members of ocs::comm::TcpConnection (CS-3748).
 */

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <sys/poll.h>

#include "comm/cl_tcp_framework.h"
#include "comm/cl_communication.h"
#include "comm/cl_commlib.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_FdList.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/msg_commlib.h"

#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_string_format.h"

/**
 * @brief Wait with `poll()` until connections or external file descriptors are ready
 *
 * Collects the file descriptors of the connections, of the service connection and of the external descriptors of
 * the handle, waits, and sets the ready flags (`data_read_flag`, `fd_ready_for_write`). Connections with a socket
 * error are set to CL_CLOSING.
 *
 * Locks the connection list itself, the caller must not hold its lock. The list is not locked during `poll()`:
 * the connections polled stay in `poll_con` of @p poll_handle across the unlock, and they are marked with
 * `is_read_selected` or `is_write_selected` until the list is locked again, so that
 * cl_connection_list_destroy_connections_to_close() does not free them meanwhile. When the list of external
 * descriptors cannot be locked, they are skipped for this round.
 *
 * @param poll_handle the `poll()` arrays, reused between calls
 * @param handle the handle the connections belong to
 * @param connection_list the connections to watch
 * @param service_connection the listening socket, or nullptr
 * @param timeout_val_sec how long to wait, seconds; not used for CL_W_SELECT, which waits 5 ms
 * @param timeout_val_usec how long to wait, microseconds; not used for CL_W_SELECT
 * @param select_mode whether to watch for reading, writing or both
 *
 * @return CL_RETVAL_OK if something is ready, CL_RETVAL_SELECT_TIMEOUT, CL_RETVAL_SELECT_INTERRUPT or
 *         CL_RETVAL_SELECT_ERROR from `poll()`, CL_RETVAL_NO_SELECT_DESCRIPTORS if there is nothing to wait for,
 *         else another `CL_RETVAL_*` error code
 *
 * @see `cl_com_open_connection_request_handler()`
 */
int cl_com_tcp_open_connection_request_handler(cl_com_poll_t *poll_handle, cl_com_handle_t *handle,
                                               ocs::comm::ConnectionList &connection_list,
                                               cl_com_connection_t *service_connection,
                                               int timeout_val_sec, int timeout_val_usec,
                                               cl_select_method_t select_mode) {
   int select_back;
   cl_com_connection_t *connection = nullptr;
   ocs::comm::TcpConnection *con_private = nullptr;

   int max_fd = -1;
   int server_fd = -1;
   int retval = CL_RETVAL_UNKNOWN;
   int do_read_select = 0;
   int do_write_select = 0;
   int my_errno = 0;
   int nr_of_descriptors = 0;
   int socket_error = 0;
   int get_sock_opt_error = 0;
   socklen_t socklen = sizeof(socket_error);

   struct pollfd *ufds = nullptr;
   cl_com_connection_t **ufds_con = nullptr;
   unsigned long ufds_index = 0;
   unsigned long fd_index = 0;
   int fd_offset = 2;
   struct timeval timeout;

   if (poll_handle == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "poll_handle == nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "handle == nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (select_mode == CL_RW_SELECT || select_mode == CL_R_SELECT) {
      do_read_select = 1;
   }
   if (select_mode == CL_RW_SELECT || select_mode == CL_W_SELECT) {
      do_write_select = 1;
   }

   /* TODO (SH & CR): There seems to be something missing because the need of the low timout. */
   /* TODO Handle no yet write-ready file descriptors, that write thread does not going to sleep */
   /* TODO Remove trigger_write_thread from read thread */
   if (select_mode == CL_W_SELECT) {
      timeout.tv_sec = 0;
      timeout.tv_usec = 5 * 1000; /* 5 ms */
   } else {
      timeout.tv_sec = timeout_val_sec;
      timeout.tv_usec = timeout_val_usec;
   }

   /* lock list */
   ocs::comm::ConnectionList::Lock connection_list_lock = connection_list.lock();
   // used only while the list is locked
   ocs::comm::ConnectionList::PollState &poll_state = connection_list.poll_state(connection_list_lock);

   /* first check if we have a poll_array of the correct size*/
   // one snapshot of the external descriptors sizes the poll array and fills it, so a descriptor registered
   // meanwhile cannot overflow the array
   const std::vector<ocs::comm::PollFd> external_fds =
           handle->file_descriptor_list != nullptr ? handle->file_descriptor_list->poll_fds()
                                                   : std::vector<ocs::comm::PollFd>();
   fd_offset = fd_offset + static_cast<int>(external_fds.size());
   if (poll_handle->poll_fd_count != handle->max_open_connections + fd_offset) {
      /* max_open_connections might have changed */
      int poll_return = cl_com_malloc_poll_array(poll_handle, handle->max_open_connections + fd_offset);
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* check poll_array size */
   if (poll_handle->poll_fd_count < connection_list.size(connection_list_lock) + fd_offset) {
      /* This should not happen, but we want to be on the save side */
      int poll_return = cl_com_malloc_poll_array(poll_handle, connection_list.size(connection_list_lock) + fd_offset);
      DPRINTF_LAYER(COMMT_LAYER, "max_open_connection count < current connection size - this must NOT happen!");
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* init poll_array data */
   ufds = poll_handle->poll_array.get();
   ufds_con = poll_handle->poll_con.get();

   /* cleanup first arrays */
   ufds_con[ufds_index] = nullptr;
   memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));

   if (service_connection != nullptr && do_read_select != 0) {
      ocs::comm::TcpConnection *private_com = nullptr;
      int tmp_retval = CL_RETVAL_OK;

      /* this is to come out of select when for new connections */
      if (service_connection->tcp == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "service framework is not initalized");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      if (service_connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
         DPRINTF_LAYER(COMMT_LAYER, "service connection is no service handler");
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }
      service_connection->is_read_selected = false;
      private_com = service_connection->tcp.get();
      /* check if service is already in listen mode. This might happen
         when only_prepare_service was set to true at
         ocs::comm::TcpConnection::listen() */
      if (private_com->sockfd == -1 && private_com->pre_sockfd != -1) {
         /* finalize server socket setup */
         tmp_retval = private_com->finish_listen(*service_connection);
         if (tmp_retval != CL_RETVAL_OK) {
            return tmp_retval;
         } else {
            private_com->pre_sockfd = -1;
         }
      }
      server_fd = private_com->sockfd;
      max_fd = std::max(max_fd, server_fd);

      ufds_con[ufds_index] = service_connection;
      ufds[ufds_index].fd = server_fd;
      ufds[ufds_index].events = POLLIN | POLLPRI;
      ufds_index++;
      ufds_con[ufds_index] = nullptr;
      memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
      service_connection->is_read_selected = true;
      nr_of_descriptors++;
      service_connection->data_read_flag = CL_COM_DATA_NOT_READY;
   }

   /* reset connection data_read flags */
   for (cl_com_connection_t *const listed : connection_list.connections(connection_list_lock)) {
      connection = listed;

      if ((con_private = connection->tcp.get()) == nullptr) {
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMT_LAYER, "no private data pointer");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      if (do_read_select != 0) {
         connection->is_read_selected = false;
      }
      if (do_write_select != 0) {
         connection->is_write_selected = false;
      }

      if (con_private->sockfd >= 0) {
         switch (connection->framework_type) {
            case CL_CT_TCP:
            case CL_CT_SSL_TLS: {
               switch (connection->connection_state) {
                  case CL_CLOSING:
                     if (connection->connection_sub_state != CL_COM_SHUTDOWN_DONE) {
                        if (do_read_select != 0) {
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events = POLLIN | POLLPRI;
                           ufds_con[ufds_index] = connection;
                           connection->is_read_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           nr_of_descriptors++;
                           connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                        if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                           /* this is to come out of select when data is ready to write */
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events |= POLLOUT;
                           ufds_con[ufds_index] = connection;
                           connection->is_write_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }

                        if (ufds[ufds_index].events) {
                           ufds_index++;
                           ufds_con[ufds_index] = nullptr;
                           memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                        }
                     }
                     break;
                  case CL_CONNECTED:
                     if (connection->connection_sub_state != CL_COM_DONE) {
                        if (do_read_select != 0) {
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events = POLLIN | POLLPRI;
                           ufds_con[ufds_index] = connection;
                           connection->is_read_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           nr_of_descriptors++;
                           connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                        if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                           /* this is to come out of select when data is ready to write */
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events |= POLLOUT;
                           ufds_con[ufds_index] = connection;
                           connection->is_write_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }

                        if (ufds[ufds_index].events) {
                           ufds_index++;
                           ufds_con[ufds_index] = nullptr;
                           memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                        }
                     }
                     break;
                  case CL_ACCEPTING:
                     // TLS handshake, see ocs::comm::TcpConnection::complete_accept(): wait for data
                     // from the client, and for a writable socket only when the handshake has
                     // data to send - the same as for the commlib protocol in CL_CONNECTING
                  case CL_CONNECTING:
                     if (do_read_select != 0) {
                        ufds[ufds_index].fd = con_private->sockfd;
                        ufds[ufds_index].events = POLLIN | POLLPRI;
                        ufds_con[ufds_index] = connection;
                        connection->is_read_selected = true;
                        max_fd = std::max(max_fd, con_private->sockfd);
                        nr_of_descriptors++;
                        connection->data_read_flag = CL_COM_DATA_NOT_READY;
                     }
                     if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                        /* this is to come out of select when data is ready to write */
                        ufds[ufds_index].fd = con_private->sockfd;
                        ufds[ufds_index].events |= POLLOUT;
                        ufds_con[ufds_index] = connection;
                        connection->is_write_selected = true;
                        max_fd = std::max(max_fd, con_private->sockfd);
                        connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                     }

                     if (ufds[ufds_index].events) {
                        ufds_index++;
                        ufds_con[ufds_index] = nullptr;
                        memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                     }
                     break;
                  case CL_OPENING:
                     DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state: %s",
                                   cl_com_get_connection_sub_state(connection));
                     switch (connection->connection_sub_state) {
                        case CL_COM_OPEN_INIT:
                        case CL_COM_OPEN_CONNECT: {
                           if (do_read_select != 0) {
                              connection->data_read_flag = CL_COM_DATA_READY;
                           }
                           break;
                        }
                        case CL_COM_OPEN_CONNECTED:
                        case CL_COM_OPEN_CONNECT_IN_PROGRESS: {
                           if (do_read_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events = POLLIN | POLLPRI;
                              ufds_con[ufds_index] = connection;
                              connection->is_read_selected = true;
                              max_fd = std::max(max_fd, con_private->sockfd);
                              nr_of_descriptors++;
                              connection->data_read_flag = CL_COM_DATA_NOT_READY;
                           }
                           if (do_write_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events |= POLLOUT;
                              ufds_con[ufds_index] = connection;
                              connection->is_write_selected = true;
                              max_fd = std::max(max_fd, con_private->sockfd);
                              connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                              connection->data_write_flag = CL_COM_DATA_READY;
                           }
                           if (ufds[ufds_index].events) {
                              ufds_index++;
                              ufds_con[ufds_index] = nullptr;
                              memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                           }
                           break;
                        }
                        case CL_COM_OPEN_SSL_CONNECT: {
                           // TLS handshake, see ocs::comm::TcpConnection::open(): wait for data from
                           // the server, and for a writable socket only when the handshake has
                           // data to send
                           if (do_read_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events = POLLIN | POLLPRI;
                              ufds_con[ufds_index] = connection;
                              connection->is_read_selected = true;
                              max_fd = MAX(max_fd, con_private->sockfd);
                              nr_of_descriptors++;
                              connection->data_read_flag = CL_COM_DATA_NOT_READY;
                           }
                           if (connection->data_write_flag == CL_COM_DATA_READY &&
                               do_write_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events |= POLLOUT;
                              ufds_con[ufds_index] = connection;
                              connection->is_write_selected = true;
                              max_fd = MAX(max_fd, con_private->sockfd);
                              connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                           }
                           if (ufds[ufds_index].events) {
                              ufds_index++;
                              ufds_con[ufds_index] = nullptr;
                              memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                           }
                           break;
                        }
                        default:
                           break;
                     }
                     break;
                  case CL_DISCONNECTED:
                     break;
               }
               break;
            }
            case CL_CT_UNDEFINED: {
               DPRINTF_LAYER(COMMT_LAYER, "ignoring unexpected connection type: %s",
                             cl_com_get_framework_type(connection));
            }
         }
      }
   }

   /* add the external file descriptors to the FD_SETS */
   {
      /* TODO(SH): Use memsetting like in the sceanrio above */
      for (const ocs::comm::PollFd &poll_fd : external_fds) {
         if (do_read_select == 1 || do_write_select == 1) {
            ufds[ufds_index].fd = poll_fd.fd;
            if (do_read_select == 1) {
               ufds[ufds_index].events |= POLLIN | POLLPRI;
            }
            if (do_write_select == 1) {
               if (poll_fd.ready_for_writing) {
                  ufds[ufds_index].events |= POLLOUT;
               }
            }
            max_fd = std::max(max_fd, poll_fd.fd);
            ufds_index++;
            ufds_con[ufds_index] = nullptr;
            memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
            nr_of_descriptors++;
         }
      }
   }

   /* we don't have any file descriptor for select(), find out why: */
   if (max_fd == -1) {
      DPRINTF_LAYER(COMMT_LAYER, "max fd = %d", max_fd);
/* TODO: remove CL_W_SELECT and CL_R_SELECT handling and use one handling for 
         CL_W_SELECT, CL_R_SELECT and CL_RW_SELECT ? */
      if (select_mode == CL_W_SELECT) {
         /* return immediate for only write select ( only called by write thread) */
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMT_LAYER, "returning, because of no select descriptors (CL_W_SELECT)");
         return CL_RETVAL_NO_SELECT_DESCRIPTORS;
      } else {

         /* (only when not multithreaded): 
          *    don't return immediately when the last call to this function was also
          *    with no possible descriptors! ( which may be caused by a not connectable service )
          *    This must be done to prevent the application to poll endless ( with 100% CPU usage)
          *
          *    we have no file descriptors, but we do a select with standard timeout
          *    because we don't want to overload the cpu by endless trigger() calls 
          *    from application when there is no connection client 
          *    (no descriptors part 1)
          *
          *    we have a handler of the connection list, try to find out if 
          *    this is the first call without guilty file descriptors 
          */
         if (poll_state.select_not_called_count < 3) {
            DPRINTF_LAYER(COMMT_LAYER, "no usable file descriptor for select() call nr.: %d",
                          poll_state.select_not_called_count);
            poll_state.select_not_called_count += 1;
            connection_list_lock.unlock();
            return CL_RETVAL_NO_SELECT_DESCRIPTORS;
         } else {
            DPRINTF_LAYER(COMMT_LAYER, "no usable file descriptors (repeated!) - select() will be used for wait");
            poll_state.select_not_called_count = 0;
            DPRINTF_LAYER(COMMT_LAYER, "no select descriptors");
            connection_list_lock.unlock();
            sge_sleep(timeout.tv_sec, timeout.tv_usec);
            return CL_RETVAL_NO_SELECT_DESCRIPTORS;
         }
      }
   }


   /* TODO: Fix this problem (multithread mode):
    *       find a way to wake up select when a new connection was added by another thread
    *       (perhaps with dummy read file descriptor)
    */
   if (nr_of_descriptors != poll_state.last_nr_of_descriptors &&
       nr_of_descriptors == 1 && service_connection != nullptr && do_read_select != 0) {
      /* This is to return as fast as possible if this connection has a service and
          a client was disconnected */

      /* a connection is done, and no more connections (beside service connection itself) is alive,
         return to application as fast as possible, don't wait for a new connect */
      poll_state.last_nr_of_descriptors = nr_of_descriptors;
      connection_list_lock.unlock();
      DPRINTF_LAYER(COMMT_LAYER, "last connection closed");
      retval = CL_RETVAL_NO_SELECT_DESCRIPTORS;
   } else {

      poll_state.last_nr_of_descriptors = nr_of_descriptors;

      connection_list_lock.unlock();

      errno = 0;
      select_back = poll(ufds, ufds_index, timeout.tv_sec * 1000 + timeout.tv_usec / 1000);
      my_errno = errno;

      switch (select_back) {
         case -1: {
            /*
             * poll() and select() set errno to EINTR if interrupted
             */
            if (my_errno == EINTR) {
               DPRINTF_LAYER(COMMT_LAYER, "select interrupted (errno=EINTR)");
               retval = CL_RETVAL_SELECT_INTERRUPT;
               break;
            }

            DPRINTF_LAYER(COMMT_LAYER, "select error %s", ocs_strerror(my_errno));
            retval = CL_RETVAL_SELECT_ERROR;

            /*
             * 1) select() set errno to EBADF for not valid file descriptors
             * 2) poll() and select() set errno to EINVAL for file descriptors that are
             *    > OPEN_MAX or FD_SETSIZE
             * => In both cases we check the filedescriptors with get_sock_opt()
             */
            if (my_errno == EBADF || my_errno == EINVAL) {
               if (my_errno == EBADF) {
                  DPRINTF_LAYER(COMMT_LAYER, "errno=EBADF, checking file descriptors");
               } else {
                  DPRINTF_LAYER(COMMT_LAYER, "errno=EINVAL, checking file descriptors");
               }
               /* now check all file descriptors and close those which errors */
               connection_list_lock.lock();
               for (cl_com_connection_t *const listed : connection_list.connections(connection_list_lock)) {
                  connection = listed;
                  con_private = connection->tcp.get();
                  socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
                  get_sock_opt_error = getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
                  get_sock_opt_error = getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error, &socklen);
#endif
                  if (socket_error != 0 || get_sock_opt_error != 0) {
                     /* getsockopt() itself can fail. socket_error is then left untouched at 0 and
                      * strerror(0) reads "Success", so the message claims success while a connection
                      * is being closed because of an error, and the real reason is lost. In that case
                      * errno belongs to getsockopt(); nothing has overwritten it yet, because only
                      * assignments stand between the call and this point. */
                     const int reported_error = (get_sock_opt_error != 0) ? errno : socket_error;
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     DPRINTF_LAYER(COMMT_LAYER, "select() or poll() - socket error is: %s",
                                   ocs_strerror(reported_error));
                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR,
                                                       ocs_strerror(reported_error));

                     if (connection->remote != nullptr) {
                        std::string error_text;
                        ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                 connection->remote->comp_host.c_str(),
                                                 connection->remote->comp_name.c_str(),
                                                 connection->remote->comp_id);
                        DPRINTF_LAYER(COMMT_LAYER, "select error: %s", error_text.c_str());
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, error_text.c_str());
                     }
                  }
               }
               connection_list_lock.unlock();
               /* look for a broken external file descriptor call its callback function and remove it afterwards */
               if (handle->file_descriptor_list != nullptr) {
                  for (fd_index = 0; fd_index < ufds_index; fd_index++) {
                     if (ufds_con[fd_index] != nullptr) {
                        continue;
                     }
                     if (ufds[fd_index].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                        handle->file_descriptor_list->hang_up(ufds[fd_index].fd, ufds[fd_index].revents);
                     }
                  }
               }
               break;
            }
            DPRINTF_LAYER(COMMT_LAYER, "unexpected errno value: %d", (int) my_errno);
            break;
         }
         case 0:
            DPRINTF_LAYER(COMMT_LAYER, "----->>>>>>>>>>> poll() timeout <<<<<<<<<<<<<<<<<---");
            retval = CL_RETVAL_SELECT_TIMEOUT;
            break;
         default:
         {
            connection_list_lock.lock();
            /* now set the read flags for connections where data is available */
            for (fd_index = 0; fd_index < ufds_index; fd_index++) {
               connection = ufds_con[fd_index];
               if (connection != nullptr) {
                  if (do_read_select != 0) {
                     if (ufds[fd_index].revents & (POLLIN | POLLPRI)) {
                        connection->data_read_flag = CL_COM_DATA_READY;
                     }
                     connection->is_read_selected = false;
                  }
                  if (do_write_select != 0) {
                     if (ufds[fd_index].revents & POLLOUT) {
                        connection->fd_ready_for_write = CL_COM_DATA_READY;
                     }
                     connection->is_write_selected = false;
                  }

                  /* Do we have poll errors ? */
                  if ((ufds[fd_index].revents & (POLLERR | POLLHUP | POLLNVAL)) && connection != service_connection) {
                     if (ufds[fd_index].revents & POLLNVAL) {
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLNVAL is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLERR) {
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLERR is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLHUP) {
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLHUP is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     /* check the connection */
                     con_private = connection->tcp.get();
                     socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
                     get_sock_opt_error = getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
                     get_sock_opt_error = getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error,
                                                     &socklen);
#endif
                     if (socket_error != 0 || get_sock_opt_error != 0) {
                        /* getsockopt() itself can fail. socket_error is then left untouched at 0 and
                         * strerror(0) reads "Success", so the message claims success while a connection
                         * is being closed because of an error, and the real reason is lost. In that case
                         * errno belongs to getsockopt(); nothing has overwritten it yet, because only
                         * assignments stand between the call and this point. */
                        const int reported_error = (get_sock_opt_error != 0) ? errno : socket_error;
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                        DPRINTF_LAYER(COMMT_LAYER, "socket error: %s", ocs_strerror(reported_error));
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR,
                                                          ocs_strerror(reported_error));
                        if (connection->remote != nullptr) {
                           std::string error_text;
                           ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                    connection->remote->comp_host.c_str(),
                                                    connection->remote->comp_name.c_str(),
                                                    connection->remote->comp_id);
                           DPRINTF_LAYER(COMMT_LAYER, "poll() revents error: %s", error_text.c_str());
                           cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, error_text.c_str());
                        }
                     }
                  }
               }
               /* look for external file descriptors and set its ready flags */
               if (handle->file_descriptor_list != nullptr) {
                  handle->file_descriptor_list->set_poll_result(
                          ufds[fd_index].fd, do_read_select == 1, (ufds[fd_index].revents & (POLLIN | POLLPRI)) != 0,
                          do_write_select == 1, (ufds[fd_index].revents & POLLOUT) != 0);
               }
            }
            connection_list_lock.unlock();
            return CL_RETVAL_OK; /* OK - done */
         } /* default */
      } /* switch */
   }
   /* 
    * reset all is_XXXXX_selected flags for the connection
    */
   connection_list_lock.lock();
   for (fd_index = 0; fd_index < ufds_index; fd_index++) {
      connection = ufds_con[fd_index];
      if (connection != nullptr) {
         if (do_read_select != 0) {
            connection->is_read_selected = false;
         }
         if (do_write_select != 0) {
            connection->is_write_selected = false;
         }
      }
   }
   connection_list_lock.unlock();

   return retval;
}
