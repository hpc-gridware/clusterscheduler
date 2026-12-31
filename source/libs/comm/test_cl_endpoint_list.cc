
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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: the endpoint list
 *
 * Defines endpoints, reads their ports and autoclose modes back, and lets
 * entries expire.
 *
 * @note Not registered with ctest; run it by hand.
 */


#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_EndpointList.h"
#include "test_cl_number.h"

/** @brief Print every entry of an endpoint list
 * @param endpoint_list the list
 * @return nothing
 */
static void
print_endpoints(const ocs::comm::EndpointList &endpoint_list) {
   for (const ocs::comm::EndpointEntry &entry : endpoint_list.entries()) {
      printf("actual endpoint: %s/%s/%lu (service:%d) (is_static:%d) (last_used:%ld)\n",
             entry.comp_host.c_str(), entry.comp_name.c_str(), entry.comp_id, entry.service_port,
             entry.is_static, entry.last_used);
   }
}

/** @brief The service port of an endpoint, as cl_com_get_known_endpoint_port() reports it
 * @param endpoint_list the list
 * @param endpoint the endpoint
 * @param service_port receives the port, 0 if the list has no entry
 * @return #CL_RETVAL_OK, or #CL_RETVAL_UNKNOWN_ENDPOINT if the list has no entry
 */
static int
get_service_port(const ocs::comm::EndpointList &endpoint_list, const cl_com_endpoint_t &endpoint, int *service_port) {
   const std::optional<ocs::comm::EndpointEntry> entry = endpoint_list.find(endpoint);
   *service_port = entry ? entry->service_port : 0;
   return entry ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN_ENDPOINT;
}

/** @brief Run the test
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int
main(int argc, char **argv) {
   int retval = 0;
   unsigned long arg = 2;
   int touches = 5;
   int service_port = 0;
   std::string local_host;
   struct in_addr in_addr;
   ocs::comm::EndpointList *endpoint_list = nullptr;
   cl_com_endpoint_t *last_endpoint = nullptr;
   cl_com_handle_t *handle = nullptr;

   in_addr.s_addr = 0;


   if (argc < 3) {
      printf("usage: test_cl_endpoint_list <DEBUGLEVEL> endpoint_names\n");
      exit(1);
   }

   printf("\nfirst testing only endpoint list functionality ...\n");
   printf("================================================================\n");

   sleep(4);

   printf("commlib setup ...\n");
   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   retval = cl_com_setup_commlib(CL_NO_THREAD);
   printf("%s\n\n", ocs::comm::error_text(retval));


   printf("setup endpoint list ...\n");
   endpoint_list = new ocs::comm::EndpointList(5, 2);
   printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));


   while (argv[arg] != nullptr) {
      cl_com_endpoint_t *new_ep = nullptr;

      printf("append \"%s\" (static):\n", argv[arg]);
      new_ep = cl_com_create_endpoint(argv[arg], "name", 1, &in_addr);
      endpoint_list->define(*new_ep, 1024 + arg, CL_CM_AC_DISABLED, true, time(nullptr));
      printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));
      endpoint_list->define(*new_ep, 1024 + arg, CL_CM_AC_DISABLED, true, time(nullptr));
      printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));

      cl_com_free_endpoint(&new_ep);


      printf("append \"%s\" (non static):\n", argv[arg]);
      new_ep = cl_com_create_endpoint(argv[arg], "name", 2, &in_addr);
      endpoint_list->define(*new_ep, 1024 + arg, CL_CM_AC_DISABLED, false, time(nullptr));
      printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));
      cl_com_free_endpoint(&new_ep);

      arg++;
   }

   arg--;
   last_endpoint = cl_com_create_endpoint(argv[arg], "name", 2, &in_addr);


   printf("list data:\n");
   printf("entry life time:   %ld\n", endpoint_list->entry_life_time());
   printf("refresh interval:  %ld\n", endpoint_list->refresh_interval());
   printf("last refresh time: %ld\n", endpoint_list->last_refresh_time());

   print_endpoints(*endpoint_list);


   arg = static_cast<unsigned long>(endpoint_list->size());
   arg = arg / 2;
   while (static_cast<unsigned long>(endpoint_list->size()) != arg) {
      printf("waiting for list count getting %ld\n", arg);
      printf("elements in list: %lu\n", static_cast<unsigned long>(endpoint_list->size()));
      sleep(1);

      print_endpoints(*endpoint_list);


      if (static_cast<unsigned long>(endpoint_list->size()) == arg + 1 && touches > 0) {
         touches--;
      }

      if (touches) {
         printf("touch endpoint %s/%s/%ld:\n", last_endpoint->comp_host.c_str(), last_endpoint->comp_name.c_str(),
                last_endpoint->comp_id);
         endpoint_list->define(*last_endpoint, 1024 + arg, CL_CM_AC_DISABLED, false, time(nullptr));
         printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));
      }

      printf("try to get port for endpoint %s/%s/%ld:\n", last_endpoint->comp_host.c_str(),
             last_endpoint->comp_name.c_str(),
             last_endpoint->comp_id);
      retval = get_service_port(*endpoint_list, *last_endpoint, &service_port);
      printf("%s\n", ocs::comm::error_text(retval));
      printf("-> port is %d\n\n", service_port);

      cl_com_endpoint_list_refresh(endpoint_list);
   }

   printf("touch endpoint %s/%s/%ld:\n", last_endpoint->comp_host.c_str(), last_endpoint->comp_name.c_str(),
          last_endpoint->comp_id);
   retval = get_service_port(*endpoint_list, *last_endpoint, &service_port);

   if (retval == CL_RETVAL_OK) {
      printf("error this endpoint should not be in list\n");
      exit(1);
   } else {
      printf("%s (hint: last action must have produced an error)\n\n", ocs::comm::error_text(retval));
   }

   printf("try to get port for endpoint %s/%s/%ld:\n", last_endpoint->comp_host.c_str(),
          last_endpoint->comp_name.c_str(),
          last_endpoint->comp_id);
   retval = get_service_port(*endpoint_list, *last_endpoint, &service_port);
   if (retval == CL_RETVAL_OK) {
      printf("error this endpoint should not be in list\n");
      exit(1);
   } else {
      printf("%s (hint: last action must have produced an error)\n\n", ocs::comm::error_text(retval));
   }


   cl_com_free_endpoint(&last_endpoint);


   arg = 2;
   while (argv[arg] != nullptr) {
      cl_com_endpoint_t *new_ep = nullptr;
      printf("elements in list: %lu\n", static_cast<unsigned long>(endpoint_list->size()));
      printf("delete %s/%s/%ld (static):\n", argv[arg], "name", (unsigned long) 1);
      new_ep = cl_com_create_endpoint(argv[arg], "name", 1, &in_addr);
      retval = endpoint_list->undefine(*new_ep) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN_ENDPOINT;
      printf("%s\n\n", ocs::comm::error_text(retval));
      cl_com_free_endpoint(&new_ep);
      arg++;
      printf("elements in list: %lu\n", static_cast<unsigned long>(endpoint_list->size()));
   }


   printf("cleanup endpoint list ...\n");
   delete endpoint_list;
   endpoint_list = nullptr;
   printf("%s\n\n", ocs::comm::error_text(CL_RETVAL_OK));


   printf("commlib cleanup ...\n");
   retval = cl_com_cleanup_commlib();
   printf("%s\n\n", ocs::comm::error_text(retval));


   printf("\nnow testing commlib endpoint list functionality without threads ...\n");
   printf("===================================================================\n");
   sleep(4);

   printf("commlib setup ...\n");
   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   retval = cl_com_setup_commlib(CL_NO_THREAD);
   printf("%s\n\n", ocs::comm::error_text(retval));

   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 4545, CL_TCP_DEFAULT, "client", 1, 1, 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }


   ocs::comm::HostResolve::gethostname(&local_host, nullptr, nullptr, nullptr);

   if (cl_com_get_endpoint_list() != nullptr) {
      printf("setting entry life time to 10 seconds\n");
      cl_com_get_endpoint_list()->set_entry_life_time(10);
   }

   printf("append endpoint host/name/1 on (port 1024) (not static)...\n");
   retval = cl_com_append_known_endpoint_from_name(local_host.c_str(), "name", 1, 1024, CL_CM_AC_DISABLED, false);
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("append endpoint host/name/2 on (port 1025) (static)...\n");
   retval = cl_com_append_known_endpoint_from_name(local_host.c_str(), "name", 2, 1025, CL_CM_AC_DISABLED, true);
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("try to get port for endpoint host/name/1...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1024) {
      printf("port is not 1024\n");
      exit(1);
   }

   printf("try to get port for endpoint host/name/2...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 2, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1025) {
      printf("port is not 1025\n");
      exit(1);
   }


   service_port = 0;

   while ((retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port)) ==
          CL_RETVAL_OK) {
      printf("try to get port for endpoint host/name/1...\n");
      printf("port is %d\n", service_port);
      printf("%s\n\n", ocs::comm::error_text(retval));
      cl_commlib_trigger(handle, 1);
      service_port = 0;
   }

   cl_commlib_shutdown_handle(handle, false);

   printf("try to get port for endpoint host/name/1...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n", ocs::comm::error_text(retval));
   printf("(last error was expected!)\n");

   printf("try to get port for endpoint host/name/2...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 2, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1025) {
      printf("port is not 1025\n");
      exit(1);
   }

   if (static_cast<unsigned long>(cl_com_get_endpoint_list()->size()) != 1) {
      printf("error: number of endpoint entries should be 1\n");
      exit(1);
   }

   printf("remove known endpoint ... host/name/2\n");
   retval = cl_com_remove_known_endpoint_from_name(local_host.c_str(), "name", 2);
   printf("%s\n\n", ocs::comm::error_text(retval));

   if (static_cast<unsigned long>(cl_com_get_endpoint_list()->size()) != 1) {
      printf("error: number of endpoint entries should be 1, but is %lu\n",
             static_cast<unsigned long>(cl_com_get_endpoint_list()->size()));
      exit(1);
   }

   printf("commlib cleanup ...\n");
   retval = cl_com_cleanup_commlib();
   printf("%s\n\n", ocs::comm::error_text(retval));


   printf("\nnow testing commlib endpoint list functionality with threads ...\n");
   printf("================================================================\n");
   sleep(4);

   printf("commlib setup ...\n");
   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   retval = cl_com_setup_commlib(CL_RW_THREAD);
   printf("%s\n\n", ocs::comm::error_text(retval));

   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 4545, CL_TCP_DEFAULT, "client", 1, 1, false);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }


   ocs::comm::HostResolve::gethostname(&local_host, nullptr, nullptr, nullptr);

   if (cl_com_get_endpoint_list() != nullptr) {
      printf("setting entry life time to 10 seconds\n");
      cl_com_get_endpoint_list()->set_entry_life_time(10);
   }

   printf("append endpoint host/name/1 on (port 1024) (not static)...\n");
   retval = cl_com_append_known_endpoint_from_name(local_host.c_str(), "name", 1, 1024, CL_CM_AC_DISABLED, false);
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("append endpoint host/name/2 on (port 1025) (static)...\n");
   retval = cl_com_append_known_endpoint_from_name(local_host.c_str(), "name", 2, 1025, CL_CM_AC_DISABLED, true);
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("try to get port for endpoint host/name/1...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1024) {
      printf("port is not 1024\n");
      exit(1);
   }

   printf("try to get port for endpoint host/name/2...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 2, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1025) {
      printf("port is not 1025\n");
      exit(1);
   }


   service_port = 0;

   while ((retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port)) ==
          CL_RETVAL_OK) {
      printf("try to get port for endpoint host/name/1...\n");
      printf("port is %d\n", service_port);
      printf("%s\n\n", ocs::comm::error_text(retval));
      cl_commlib_trigger(handle, 1);
      service_port = 0;
   }

   cl_commlib_shutdown_handle(handle, false);

   printf("try to get port for endpoint host/name/1...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 1, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n", ocs::comm::error_text(retval));
   printf("(last error was expected!)\n");

   printf("try to get port for endpoint host/name/2...\n");
   service_port = 0;
   retval = cl_com_get_known_endpoint_port_from_name(local_host.c_str(), "name", 2, &service_port);
   printf("port is %d\n", service_port);
   printf("%s\n\n", ocs::comm::error_text(retval));
   if (service_port != 1025) {
      printf("port is not 1025\n");
      exit(1);
   }

   if (static_cast<unsigned long>(cl_com_get_endpoint_list()->size()) != 1) {
      printf("error: number of endpoint entries should be 1\n");
      exit(1);
   }

   printf("remove known endpoint ... host/name/2\n");
   retval = cl_com_remove_known_endpoint_from_name(local_host.c_str(), "name", 2);
   printf("%s\n\n", ocs::comm::error_text(retval));

   if (static_cast<unsigned long>(cl_com_get_endpoint_list()->size()) != 1) {
      printf("error: number of endpoint entries should be 1\n");
      exit(1);
   }

   printf("commlib cleanup ...\n");
   retval = cl_com_cleanup_commlib();
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("main done\n");
   return 0;
}
 




