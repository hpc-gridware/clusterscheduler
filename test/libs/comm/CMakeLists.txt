#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2024-2026 HPC-Gridware GmbH
#
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
#
###########################################################################
#___INFO__MARK_END_NEW__

# test/libs/comm

add_executable(test_comm_xml_parse test_comm_xml_parse.cc)
target_include_directories(test_comm_xml_parse PRIVATE "./")
target_link_libraries(test_comm_xml_parse PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_xml_parse COMMAND test_comm_xml_parse)

add_executable(test_comm_xml_messages test_comm_xml_messages.cc)
target_include_directories(test_comm_xml_messages PRIVATE "./")
target_link_libraries(test_comm_xml_messages PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_xml_messages COMMAND test_comm_xml_messages)

add_executable(test_comm_crm_rdata test_comm_crm_rdata.cc)
target_include_directories(test_comm_crm_rdata PRIVATE "./")
target_link_libraries(test_comm_crm_rdata PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_crm_rdata COMMAND test_comm_crm_rdata)
set_tests_properties(test_comm_crm_rdata PROPERTIES TIMEOUT 60)

add_executable(test_comm_host_list test_comm_host_list.cc)
target_include_directories(test_comm_host_list PRIVATE "./")
target_link_libraries(test_comm_host_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_host_list COMMAND test_comm_host_list)

add_executable(test_comm_compare_hosts test_comm_compare_hosts.cc)
target_include_directories(test_comm_compare_hosts PRIVATE "./")
target_link_libraries(test_comm_compare_hosts PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_compare_hosts COMMAND test_comm_compare_hosts)

add_executable(test_comm_open_connection test_comm_open_connection.cc)
target_include_directories(test_comm_open_connection PRIVATE "./")
target_link_libraries(test_comm_open_connection PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_open_connection COMMAND test_comm_open_connection)

add_executable(test_comm_endpoint_list test_comm_endpoint_list.cc)
target_include_directories(test_comm_endpoint_list PRIVATE "./")
target_link_libraries(test_comm_endpoint_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_endpoint_list COMMAND test_comm_endpoint_list)

add_executable(test_comm_ssl_setup test_comm_ssl_setup.cc)
target_include_directories(test_comm_ssl_setup PRIVATE "./")
target_link_libraries(test_comm_ssl_setup PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_ssl_setup COMMAND test_comm_ssl_setup)

add_executable(test_comm_lock_paths test_comm_lock_paths.cc)
target_include_directories(test_comm_lock_paths PRIVATE "./")
target_link_libraries(test_comm_lock_paths PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_lock_paths COMMAND test_comm_lock_paths)
set_tests_properties(test_comm_lock_paths PROPERTIES TIMEOUT 120)

add_executable(test_comm_handle_lifecycle test_comm_handle_lifecycle.cc)
target_include_directories(test_comm_handle_lifecycle PRIVATE "./")
target_link_libraries(test_comm_handle_lifecycle PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_handle_lifecycle COMMAND test_comm_handle_lifecycle)
set_tests_properties(test_comm_handle_lifecycle PROPERTIES TIMEOUT 300)

add_executable(test_comm_handle_api test_comm_handle_api.cc)
target_include_directories(test_comm_handle_api PRIVATE "./")
target_link_libraries(test_comm_handle_api PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_handle_api COMMAND test_comm_handle_api)
set_tests_properties(test_comm_handle_api PROPERTIES TIMEOUT 120)

# CS-3788: the handle API of cl_commlib.cc pinned before its refactoring; replaces gettimeofday() and, on Linux,
# accept() in the test binary and finds the C library's accept() with dlsym()
add_executable(test_comm_handle test_comm_handle.cc)
target_include_directories(test_comm_handle PRIVATE "./")
target_link_libraries(test_comm_handle PRIVATE comm commlists uti ${SGE_LIBS} ${CMAKE_DL_LIBS})
add_test(NAME test_comm_handle COMMAND test_comm_handle)
set_tests_properties(test_comm_handle PROPERTIES TIMEOUT 180)

add_executable(test_comm_fd_list test_comm_fd_list.cc)
target_include_directories(test_comm_fd_list PRIVATE "./")
target_link_libraries(test_comm_fd_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_fd_list COMMAND test_comm_fd_list)
set_tests_properties(test_comm_fd_list PROPERTIES TIMEOUT 60)

add_executable(test_comm_handle_list test_comm_handle_list.cc)
target_include_directories(test_comm_handle_list PRIVATE "./")
target_link_libraries(test_comm_handle_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_handle_list COMMAND test_comm_handle_list)
set_tests_properties(test_comm_handle_list PROPERTIES TIMEOUT 60)

add_executable(test_comm_app_message_queue test_comm_app_message_queue.cc)
target_include_directories(test_comm_app_message_queue PRIVATE "./")
target_link_libraries(test_comm_app_message_queue PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_app_message_queue COMMAND test_comm_app_message_queue)
set_tests_properties(test_comm_app_message_queue PROPERTIES TIMEOUT 60)

add_executable(test_comm_application_error_list test_comm_application_error_list.cc)
target_include_directories(test_comm_application_error_list PRIVATE "./")
target_link_libraries(test_comm_application_error_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_application_error_list COMMAND test_comm_application_error_list)
set_tests_properties(test_comm_application_error_list PROPERTIES TIMEOUT 60)

add_executable(test_comm_loopback test_comm_loopback.cc)
target_include_directories(test_comm_loopback PRIVATE "./")
target_link_libraries(test_comm_loopback PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_loopback COMMAND test_comm_loopback)
set_tests_properties(test_comm_loopback PROPERTIES TIMEOUT 120)

# CS-3262: the message list of a connection
add_executable(test_comm_message_list test_comm_message_list.cc)
target_include_directories(test_comm_message_list PRIVATE "./")
target_link_libraries(test_comm_message_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_message_list COMMAND test_comm_message_list)

# CS-3262: the connection list of a handle
add_executable(test_comm_connection_list test_comm_connection_list.cc)
target_include_directories(test_comm_connection_list PRIVATE "./")
target_link_libraries(test_comm_connection_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_connection_list COMMAND test_comm_connection_list)
set_tests_properties(test_comm_connection_list PROPERTIES TIMEOUT 120)

# CS-3425: closing a connection while another thread receives on the same handle must not deadlock
add_executable(test_comm_close_receive test_comm_close_receive.cc)
target_include_directories(test_comm_close_receive PRIVATE "./")
target_link_libraries(test_comm_close_receive PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_close_receive COMMAND test_comm_close_receive)
set_tests_properties(test_comm_close_receive PROPERTIES TIMEOUT 300)

# CS-3458: an acknowledged message nobody checked must not hold up the close of its connection
add_executable(test_comm_close_ack test_comm_close_ack.cc)
target_include_directories(test_comm_close_ack PRIVATE "./")
target_link_libraries(test_comm_close_ack PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_close_ack COMMAND test_comm_close_ack)
set_tests_properties(test_comm_close_ack PROPERTIES TIMEOUT 300)

# CS-3158: the last message of a client survives its shutdown with ignored timeouts, the wait for it is bounded
add_executable(test_comm_shutdown_ccrm test_comm_shutdown_ccrm.cc)
target_include_directories(test_comm_shutdown_ccrm PRIVATE "./")
target_link_libraries(test_comm_shutdown_ccrm PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_shutdown_ccrm COMMAND test_comm_shutdown_ccrm)
set_tests_properties(test_comm_shutdown_ccrm PROPERTIES TIMEOUT 120)

# CS-3627: a message received on a connection that closes stays ready for the application, in its order
add_executable(test_comm_close_unread test_comm_close_unread.cc)
target_include_directories(test_comm_close_unread PRIVATE "./")
target_link_libraries(test_comm_close_unread PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_close_unread COMMAND test_comm_close_unread)
set_tests_properties(test_comm_close_unread PROPERTIES TIMEOUT 120)

# CS-3748: the plain TCP transport pinned before it is dissolved into classes; replaces write(), connect(),
# getsockopt() and gettimeofday() in the test binary and finds the C library's versions with dlsym()
add_executable(test_comm_tcp_transport test_comm_tcp_transport.cc)
target_include_directories(test_comm_tcp_transport PRIVATE "./")
target_link_libraries(test_comm_tcp_transport PRIVATE comm commlists uti ${SGE_LIBS} ${CMAKE_DL_LIBS})
add_test(NAME test_comm_tcp_transport COMMAND test_comm_tcp_transport)
set_tests_properties(test_comm_tcp_transport PROPERTIES TIMEOUT 60)

# CS-3762: the commlib connection layer pinned before it becomes ocs::comm::Connection; replaces write(),
# connect(), accept() and gettimeofday() in the test binary and finds the C library's versions with dlsym()
add_executable(test_comm_connection test_comm_connection.cc)
target_include_directories(test_comm_connection PRIVATE "./")
target_link_libraries(test_comm_connection PRIVATE comm commlists uti ${SGE_LIBS} ${CMAKE_DL_LIBS})
add_test(NAME test_comm_connection COMMAND test_comm_connection)
set_tests_properties(test_comm_connection PROPERTIES TIMEOUT 120)

# the list programs of libs/comm and libs/comm/lists, module tests since CS-3262 step 8a: they pin the lists before the
# containers are replaced
foreach (list_test test_comm_string_list test_cl_parameter_list test_comm_thread test_comm_thread_list
         test_cl_hostalias_list)
   add_executable(${list_test} ${list_test}.cc)
   target_include_directories(${list_test} PRIVATE "./")
   target_link_libraries(${list_test} PRIVATE comm commlists uti ${SGE_LIBS})
   add_test(NAME ${list_test} COMMAND ${list_test})
   set_tests_properties(${list_test} PROPERTIES TIMEOUT 60)
endforeach ()

if (INSTALL_SGE_TEST)
   install(TARGETS test_comm_xml_parse test_comm_xml_messages test_comm_crm_rdata test_comm_host_list
           test_comm_compare_hosts test_comm_open_connection
           test_comm_endpoint_list test_comm_lock_paths test_comm_loopback
           test_comm_application_error_list test_comm_fd_list test_comm_handle_list test_comm_app_message_queue
           test_comm_handle_api test_comm_handle test_comm_close_receive test_comm_message_list
           test_comm_connection_list
           test_comm_string_list test_cl_parameter_list test_comm_thread test_comm_thread_list
           test_cl_hostalias_list test_comm_ssl_setup test_comm_handle_lifecycle test_comm_close_ack
           test_comm_shutdown_ccrm test_comm_close_unread test_comm_tcp_transport test_comm_connection
           DESTINATION testbin/${SGE_ARCH})
endif ()
