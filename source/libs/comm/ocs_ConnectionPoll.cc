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
 * @brief The `poll()` loop over the connections of a handle (CS-3748)
 */

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <sys/poll.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_ConnectionPoll.h"
#include "comm/ocs_FdList.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/msg_commlib.h"

#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_string_format.h"

namespace ocs::comm {

   ConnectionPoll::~ConnectionPoll() {
      free_arrays();
   }

   int ConnectionPoll::wait(cl_com_handle_t *handle, int timeout_val_sec, int timeout_val_usec,
                            cl_select_method_t select_mode) {
      Connection *service_connection = nullptr;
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
               return wait_on(handle, *handle->connection_list, service_connection, sec_param, usec_rest, select_mode);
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

   int ConnectionPoll::wait_on(cl_com_handle_t *handle,
                               ConnectionList &connection_list,
                               Connection *service_connection,
                               int timeout_val_sec,
                               int timeout_val_usec,
                               cl_select_method_t select_mode) {
      int retval = CL_RETVAL_UNKNOWN;
      int fd_offset = 2;
      struct timeval timeout;
      Round round;

      if (handle == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "handle == nullptr");
         return CL_RETVAL_PARAMS;
      }

      if (select_mode == CL_RW_SELECT || select_mode == CL_R_SELECT) {
         round.do_read_select = true;
      }
      if (select_mode == CL_RW_SELECT || select_mode == CL_W_SELECT) {
         round.do_write_select = true;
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
      ConnectionList::Lock connection_list_lock = connection_list.lock();
      // used only while the list is locked
      ConnectionList::PollState &poll_state = connection_list.poll_state(connection_list_lock);

      /* first check if we have a poll_array of the correct size*/
      // one snapshot of the external descriptors sizes the poll array and fills it, so a descriptor registered
      // meanwhile cannot overflow the array
      const std::vector<PollFd> external_fds =
              handle->file_descriptor_list != nullptr ? handle->file_descriptor_list->poll_fds()
                                                      : std::vector<PollFd>();
      fd_offset = fd_offset + static_cast<int>(external_fds.size());
      fit_arrays(handle, connection_list, connection_list_lock, fd_offset);

      /* cleanup first arrays */
      clear_entry(round.ufds_index);

      if (service_connection != nullptr && round.do_read_select) {
         const int service_retval = select_service(round, service_connection);
         if (service_retval != CL_RETVAL_OK) {
            return service_retval;
         }
      }

      /* reset connection data_read flags */
      const int collect_retval = collect_connections(round, connection_list, connection_list_lock);
      if (collect_retval != CL_RETVAL_OK) {
         return collect_retval;
      }

      /* add the external file descriptors to the FD_SETS */
      collect_external(round, external_fds);

      /* we don't have any file descriptor for select(), find out why: */
      if (round.max_fd == -1) {
         DPRINTF_LAYER(COMMT_LAYER, "max fd = %d", round.max_fd);
         return no_descriptors(select_mode, poll_state, connection_list_lock, timeout);
      }


      /* TODO: Fix this problem (multithread mode):
       *       find a way to wake up select when a new connection was added by another thread
       *       (perhaps with dummy read file descriptor)
       */
      if (round.nr_of_descriptors != poll_state.last_nr_of_descriptors &&
          round.nr_of_descriptors == 1 && service_connection != nullptr && round.do_read_select) {
         /* This is to return as fast as possible if this connection has a service and
             a client was disconnected */

         /* a connection is done, and no more connections (beside service connection itself) is alive,
            return to application as fast as possible, don't wait for a new connect */
         poll_state.last_nr_of_descriptors = round.nr_of_descriptors;
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMT_LAYER, "last connection closed");
         retval = CL_RETVAL_NO_SELECT_DESCRIPTORS;
      } else {

         poll_state.last_nr_of_descriptors = round.nr_of_descriptors;

         connection_list_lock.unlock();

         errno = 0;
         const int select_back = ::poll(poll_array_.get(), round.ufds_index,
                                        timeout.tv_sec * 1000 + timeout.tv_usec / 1000);
         const int my_errno = errno;

         switch (select_back) {
            case -1:
               retval = poll_failed(round, handle, connection_list, connection_list_lock, my_errno);
               break;
            case 0:
               DPRINTF_LAYER(COMMT_LAYER, "----->>>>>>>>>>> poll() timeout <<<<<<<<<<<<<<<<<---");
               retval = CL_RETVAL_SELECT_TIMEOUT;
               break;
            default:
               set_ready_flags(round, handle, connection_list_lock, service_connection);
               return CL_RETVAL_OK; /* OK - done */
         } /* switch */
      }
      /*
       * reset all is_XXXXX_selected flags for the connection
       */
      reset_selected(round, connection_list_lock);

      return retval;
   }

   void ConnectionPoll::free_arrays() {
      poll_array_.reset();
      poll_con_.reset();
      poll_fd_count_ = 0;
      DPRINTF_LAYER(COMMD_LAYER, "Freed poll_handle");
   }

   void ConnectionPoll::malloc_arrays(unsigned long nr_of_malloced_connections) {
      free_arrays();

      // not initialised, as before; out of memory terminates the process (CS-3105)
      poll_array_ = std::make_unique_for_overwrite<struct pollfd[]>(nr_of_malloced_connections);
      poll_con_ = std::make_unique_for_overwrite<Connection *[]>(nr_of_malloced_connections);

      poll_fd_count_ = nr_of_malloced_connections;
      DPRINTF_LAYER(COMMD_LAYER, "nr of file descriptors fitting into the poll_array: %d", (int) poll_fd_count_);
   }

   void ConnectionPoll::fit_arrays(const cl_com_handle_t *handle, const ConnectionList &connection_list,
                                   const ConnectionList::Lock &connection_list_lock, int fd_offset) {
      if (poll_fd_count_ != handle->max_open_connections + fd_offset) {
         /* max_open_connections might have changed */
         malloc_arrays(handle->max_open_connections + fd_offset);
      }

      /* check poll_array size */
      if (poll_fd_count_ < connection_list.size(connection_list_lock) + fd_offset) {
         /* This should not happen, but we want to be on the save side */
         malloc_arrays(connection_list.size(connection_list_lock) + fd_offset);
         DPRINTF_LAYER(COMMT_LAYER, "max_open_connection count < current connection size - this must NOT happen!");
      }
   }

   void ConnectionPoll::clear_entry(unsigned long index) {
      poll_con_[index] = nullptr;
      memset(&(poll_array_[index]), 0, sizeof(struct pollfd));
   }

   int ConnectionPoll::select_service(Round &round, Connection *service_connection) {
      TcpConnection *private_com = nullptr;
      int tmp_retval = CL_RETVAL_OK;
      int server_fd = -1;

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
      round.max_fd = std::max(round.max_fd, server_fd);

      poll_con_[round.ufds_index] = service_connection;
      poll_array_[round.ufds_index].fd = server_fd;
      poll_array_[round.ufds_index].events = POLLIN | POLLPRI;
      round.ufds_index++;
      clear_entry(round.ufds_index);
      service_connection->is_read_selected = true;
      round.nr_of_descriptors++;
      service_connection->data_read_flag = CL_COM_DATA_NOT_READY;
      return CL_RETVAL_OK;
   }

   void ConnectionPoll::select_for_read(Round &round, Connection *connection, int sockfd) {
      poll_array_[round.ufds_index].fd = sockfd;
      poll_array_[round.ufds_index].events = POLLIN | POLLPRI;
      poll_con_[round.ufds_index] = connection;
      connection->is_read_selected = true;
      round.max_fd = std::max(round.max_fd, sockfd);
      round.nr_of_descriptors++;
      connection->data_read_flag = CL_COM_DATA_NOT_READY;
   }

   void ConnectionPoll::select_for_write(Round &round, Connection *connection, int sockfd) {
      poll_array_[round.ufds_index].fd = sockfd;
      poll_array_[round.ufds_index].events |= POLLOUT;
      poll_con_[round.ufds_index] = connection;
      connection->is_write_selected = true;
      round.max_fd = std::max(round.max_fd, sockfd);
      connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
   }

   void ConnectionPoll::next_entry(Round &round) {
      if (poll_array_[round.ufds_index].events) {
         round.ufds_index++;
         clear_entry(round.ufds_index);
      }
   }

   int ConnectionPoll::collect_connections(Round &round, ConnectionList &connection_list,
                                           ConnectionList::Lock &connection_list_lock) {
      for (Connection *const connection : connection_list.connections(connection_list_lock)) {
         TcpConnection *con_private = connection->tcp.get();

         if (con_private == nullptr) {
            connection_list_lock.unlock();
            DPRINTF_LAYER(COMMT_LAYER, "no private data pointer");
            return CL_RETVAL_NO_FRAMEWORK_INIT;
         }
         if (round.do_read_select) {
            connection->is_read_selected = false;
         }
         if (round.do_write_select) {
            connection->is_write_selected = false;
         }

         if (con_private->sockfd >= 0) {
            switch (connection->framework_type) {
               case CL_CT_TCP:
               case CL_CT_SSL_TLS: {
                  switch (connection->connection_state) {
                     case CL_CLOSING:
                        if (connection->connection_sub_state != CL_COM_SHUTDOWN_DONE) {
                           if (round.do_read_select) {
                              select_for_read(round, connection, con_private->sockfd);
                           }
                           if (connection->data_write_flag == CL_COM_DATA_READY && round.do_write_select) {
                              /* this is to come out of select when data is ready to write */
                              select_for_write(round, connection, con_private->sockfd);
                           }
                           next_entry(round);
                        }
                        break;
                     case CL_CONNECTED:
                        if (connection->connection_sub_state != CL_COM_DONE) {
                           if (round.do_read_select) {
                              select_for_read(round, connection, con_private->sockfd);
                           }
                           if (connection->data_write_flag == CL_COM_DATA_READY && round.do_write_select) {
                              /* this is to come out of select when data is ready to write */
                              select_for_write(round, connection, con_private->sockfd);
                           }
                           next_entry(round);
                        }
                        break;
                     case CL_ACCEPTING:
                        // TLS handshake, see ocs::comm::TcpConnection::complete_accept(): wait for data
                        // from the client, and for a writable socket only when the handshake has
                        // data to send - the same as for the commlib protocol in CL_CONNECTING
                     case CL_CONNECTING:
                        if (round.do_read_select) {
                           select_for_read(round, connection, con_private->sockfd);
                        }
                        if (connection->data_write_flag == CL_COM_DATA_READY && round.do_write_select) {
                           /* this is to come out of select when data is ready to write */
                           select_for_write(round, connection, con_private->sockfd);
                        }
                        next_entry(round);
                        break;
                     case CL_OPENING:
                        DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state: %s",
                                      connection->sub_state_name());
                        switch (connection->connection_sub_state) {
                           case CL_COM_OPEN_INIT:
                           case CL_COM_OPEN_CONNECT: {
                              if (round.do_read_select) {
                                 connection->data_read_flag = CL_COM_DATA_READY;
                              }
                              break;
                           }
                           case CL_COM_OPEN_CONNECTED:
                           case CL_COM_OPEN_CONNECT_IN_PROGRESS: {
                              if (round.do_read_select) {
                                 select_for_read(round, connection, con_private->sockfd);
                              }
                              if (round.do_write_select) {
                                 select_for_write(round, connection, con_private->sockfd);
                                 connection->data_write_flag = CL_COM_DATA_READY;
                              }
                              next_entry(round);
                              break;
                           }
                           case CL_COM_OPEN_SSL_CONNECT: {
                              // TLS handshake, see ocs::comm::TcpConnection::open(): wait for data from
                              // the server, and for a writable socket only when the handshake has
                              // data to send
                              if (round.do_read_select) {
                                 select_for_read(round, connection, con_private->sockfd);
                              }
                              if (connection->data_write_flag == CL_COM_DATA_READY && round.do_write_select) {
                                 select_for_write(round, connection, con_private->sockfd);
                              }
                              next_entry(round);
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
                                connection->framework_type_name());
               }
            }
         }
      }
      return CL_RETVAL_OK;
   }

   void ConnectionPoll::collect_external(Round &round, const std::vector<PollFd> &external_fds) {
      /* TODO(SH): Use memsetting like in the sceanrio above */
      for (const PollFd &poll_fd : external_fds) {
         if (round.do_read_select || round.do_write_select) {
            poll_array_[round.ufds_index].fd = poll_fd.fd;
            if (round.do_read_select) {
               poll_array_[round.ufds_index].events |= POLLIN | POLLPRI;
            }
            if (round.do_write_select) {
               if (poll_fd.ready_for_writing) {
                  poll_array_[round.ufds_index].events |= POLLOUT;
               }
            }
            round.max_fd = std::max(round.max_fd, poll_fd.fd);
            round.ufds_index++;
            clear_entry(round.ufds_index);
            round.nr_of_descriptors++;
         }
      }
   }

   int ConnectionPoll::no_descriptors(cl_select_method_t select_mode, ConnectionList::PollState &poll_state,
                                      ConnectionList::Lock &connection_list_lock, const struct timeval &timeout) {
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

   int ConnectionPoll::poll_failed(const Round &round, cl_com_handle_t *handle, ConnectionList &connection_list,
                                   ConnectionList::Lock &connection_list_lock, int my_errno) {
      int retval;
      int socket_error = 0;
      int get_sock_opt_error = 0;
      socklen_t socklen = sizeof(socket_error);

      /*
       * poll() and select() set errno to EINTR if interrupted
       */
      if (my_errno == EINTR) {
         DPRINTF_LAYER(COMMT_LAYER, "select interrupted (errno=EINTR)");
         retval = CL_RETVAL_SELECT_INTERRUPT;
         return retval;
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
         for (Connection *const connection : connection_list.connections(connection_list_lock)) {
            TcpConnection *con_private = connection->tcp.get();
            socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
            get_sock_opt_error = ::getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
            get_sock_opt_error = ::getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error, &socklen);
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
            for (unsigned long fd_index = 0; fd_index < round.ufds_index; fd_index++) {
               if (poll_con_[fd_index] != nullptr) {
                  continue;
               }
               if (poll_array_[fd_index].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                  handle->file_descriptor_list->hang_up(poll_array_[fd_index].fd, poll_array_[fd_index].revents);
               }
            }
         }
         return retval;
      }
      DPRINTF_LAYER(COMMT_LAYER, "unexpected errno value: %d", (int) my_errno);
      return retval;
   }

   void ConnectionPoll::set_ready_flags(const Round &round, cl_com_handle_t *handle,
                                        ConnectionList::Lock &connection_list_lock,
                                        const Connection *service_connection) {
      int socket_error = 0;
      int get_sock_opt_error = 0;
      socklen_t socklen = sizeof(socket_error);

      connection_list_lock.lock();
      /* now set the read flags for connections where data is available */
      for (unsigned long fd_index = 0; fd_index < round.ufds_index; fd_index++) {
         Connection *const connection = poll_con_[fd_index];
         if (connection != nullptr) {
            if (round.do_read_select) {
               if (poll_array_[fd_index].revents & (POLLIN | POLLPRI)) {
                  connection->data_read_flag = CL_COM_DATA_READY;
               }
               connection->is_read_selected = false;
            }
            if (round.do_write_select) {
               if (poll_array_[fd_index].revents & POLLOUT) {
                  connection->fd_ready_for_write = CL_COM_DATA_READY;
               }
               connection->is_write_selected = false;
            }

            /* Do we have poll errors ? */
            if ((poll_array_[fd_index].revents & (POLLERR | POLLHUP | POLLNVAL)) && connection != service_connection) {
               if (poll_array_[fd_index].revents & POLLNVAL) {
                  DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLNVAL is set - checking file descriptor: %d",
                                (int) poll_array_[fd_index].fd);
               }
               if (poll_array_[fd_index].revents & POLLERR) {
                  DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLERR is set - checking file descriptor: %d",
                                (int) poll_array_[fd_index].fd);
               }
               if (poll_array_[fd_index].revents & POLLHUP) {
                  DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLHUP is set - checking file descriptor: %d",
                                (int) poll_array_[fd_index].fd);
               }
               /* check the connection */
               TcpConnection *con_private = connection->tcp.get();
               socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
               get_sock_opt_error = ::getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
               get_sock_opt_error = ::getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error,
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
                    poll_array_[fd_index].fd, round.do_read_select,
                    (poll_array_[fd_index].revents & (POLLIN | POLLPRI)) != 0,
                    round.do_write_select, (poll_array_[fd_index].revents & POLLOUT) != 0);
         }
      }
      connection_list_lock.unlock();
   }

   void ConnectionPoll::reset_selected(const Round &round, ConnectionList::Lock &connection_list_lock) {
      connection_list_lock.lock();
      for (unsigned long fd_index = 0; fd_index < round.ufds_index; fd_index++) {
         Connection *const connection = poll_con_[fd_index];
         if (connection != nullptr) {
            if (round.do_read_select) {
               connection->is_read_selected = false;
            }
            if (round.do_write_select) {
               connection->is_write_selected = false;
            }
         }
      }
      connection_list_lock.unlock();
   }

} // namespace ocs::comm
